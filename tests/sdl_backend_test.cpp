// ===========================================================================
// raylib's SDL3 backend, asked through SDL itself: a gamepad that SDL makes up,
// a mouse with more buttons than raylib has, a word from an input method, and a
// start with no display. Each was wrong in raylib as released, and our patches
// say so beside them (thirdparty/raylib/PATCHES.md).
//
//   [linux] backend = "sdl" in rmp.toml, and then
//   cmake --preset debug -DBUILD_UI_TESTS=ON
//   cmake --build --preset debug --target sdl_backend_test
//   ./build/debug/sdl_backend_test        (CI: xvfb-run -a)
//
// The canary runs it, in the builds that ask for that backend. On any other
// there is nothing to ask: it says so and passes.
//
// It prints a line per check, and its exit status is the verdict.
// ===========================================================================

#include <cstdio>

#if !defined(RMP_TEST_SDL3)

int main() {
    std::puts("ok    raylib was built on another backend: nothing of SDL's to ask");
    return 0;
}

#else

#include <SDL3/SDL.h>
#include <raylib.h>

#include <cmath>
#include <cstdint>
#include <string_view>

namespace {

struct {
    int failures = 0;
} results;

void check(const bool ok, const std::string_view what) {
    std::printf("%s  %.*s\n", ok ? "ok  " : "FAIL", static_cast<int>(what.size()),
                what.data());
    if (!ok) ++results.failures;
}

void frames(const int count) {
    for (int i = 0; i < count; ++i) {
        BeginDrawing();
        ClearBackground(BLACK);
        EndDrawing();
    }
}

bool near(const float a, const float b) { return std::fabs(a - b) < 0.01F; }

void push_button(const int button, const bool down) {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = static_cast<Uint8>(button);
    event.button.down = down;
    SDL_PushEvent(&event);
}

// With no display there is no window, and the program goes on to say so.
void starts_with_no_display() {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "none-of-them");
    InitWindow(320, 200, "no display");
    check(!IsWindowReady(),
          "with no display there is no window, and the program is alive to say it");
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

void hears_the_mouse() {
    const unsigned int before = GetMouseButtonPressCount(MOUSE_BUTTON_LEFT);
    push_button(SDL_BUTTON_LEFT, true);
    push_button(SDL_BUTTON_LEFT, false);
    push_button(SDL_BUTTON_LEFT, true);
    push_button(SDL_BUTTON_LEFT, false);
    frames(1);
    check(GetMouseButtonPressCount(MOUSE_BUTTON_LEFT) - before == 2,
          "two clicks in one frame are two");
    push_button(SDL_BUTTON_RIGHT, true);
    frames(1);
    check(IsMouseButtonDown(MOUSE_BUTTON_RIGHT) &&
              !IsMouseButtonDown(MOUSE_BUTTON_MIDDLE),
          "SDL's third button is raylib's right one");
    push_button(SDL_BUTTON_RIGHT, false);
    // Under ASan and UBSan, which stop the program at the first one that is wrong.
    for (const int button : { 0, 8, 9, 12, 32, 255 }) {
        push_button(button, true);
        push_button(button, false);
    }
    frames(1);
    check(true, "a mouse with 255 buttons writes nowhere it should not");
}

void hears_a_word() {
    while (GetCharPressed() != 0) {
    }
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.text = "a\u00f1\u65e5";
    SDL_PushEvent(&event);
    PollInputEvents();
    const int first = GetCharPressed();
    const int second = GetCharPressed();
    const int third = GetCharPressed();
    check(first == 'a' && second == 0xF1 && third == 0x65E5 && GetCharPressed() == 0,
          "a word of an input method is every letter of it");
}

void plays_with_a_gamepad() {
    SDL_VirtualJoystickDesc pad;
    SDL_INIT_INTERFACE(&pad);
    pad.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    pad.naxes = SDL_GAMEPAD_AXIS_COUNT;
    pad.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    pad.axis_mask = (1U << SDL_GAMEPAD_AXIS_COUNT) - 1U;
    pad.button_mask = (1U << SDL_GAMEPAD_BUTTON_COUNT) - 1U;
    pad.name = "A pad of the test's";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&pad);
    frames(3);
    check(id != 0 && IsGamepadAvailable(0), "a gamepad that is plugged in is there");
    // SDL's own handle, which SDL owns and closes.
    SDL_Joystick *stick = SDL_GetJoystickFromID(id); // NOLINT(custom-rmp-raw-pointer)
    if (stick == nullptr) {
        check(false, "SDL opened it");
        return;
    }
    const auto trigger = [] {
        return GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_TRIGGER);
    };
    check(near(trigger(), -1.0F), "a trigger at rest is -1");
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, INT16_MAX);
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, INT16_MAX);
    SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, true);
    frames(2);
    check(near(trigger(), 1.0F) && IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_TRIGGER_2),
          "all the way down it is 1, and a button");
    check(near(GetGamepadAxisMovement(0, GAMEPAD_AXIS_LEFT_X), 1.0F),
          "a stick to the right is 1");
    check(IsGamepadButtonDown(0, GAMEPAD_BUTTON_RIGHT_FACE_DOWN),
          "the button below is down");
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, INT16_MIN);
    frames(2);
    check(near(trigger(), -1.0F) &&
              !IsGamepadButtonDown(0, GAMEPAD_BUTTON_LEFT_TRIGGER_2),
          "let go of, it is -1 again and no button");
    SDL_DetachVirtualJoystick(id);
    frames(2);
    check(!IsGamepadAvailable(0), "and unplugged it is gone");
}

} // namespace

int main() {
    SetTraceLogLevel(LOG_WARNING);
    starts_with_no_display();
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(320, 200, "sdl_backend_test");
    if (!IsWindowReady()) {
        std::puts("FAIL  no window: this needs a display (CI runs it under xvfb-run -a)");
        return 1;
    }
    frames(2);
    hears_the_mouse();
    hears_a_word();
    plays_with_a_gamepad();
    CloseWindow();
    return results.failures == 0 ? 0 : 1;
}

#endif
