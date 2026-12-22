// ===========================================================================
// Taps shorter than a frame, through a real window: the X server sends a key or
// a button down and up again before the game's next frame looks, and
// rmp::input, a scene's _input() and rmp::ui all have to hear it.
//
//   cmake --preset debug -DBUILD_UI_TESTS=ON
//   cmake --build --preset debug --target input_tap_test
//   ./build/debug/input_tap_test        (CI: xvfb-run -a)
//
// tests/input_event_test.cpp writes the devices by hand; this is the half it
// cannot see, raylib's -- the press counter and the key queue our patches add
// (thirdparty/raylib/PATCHES.md), in whichever backend this was built with.
// Without the patches it hears nothing: the state raylib keeps says, at every
// frame, that nothing is down.
//
// It prints a line per check, and its exit status is the verdict. The window is
// hidden. The events are X11's, so anywhere else it says so and passes.
// ===========================================================================

#include "x11_hand.h"

#include "../src/rmp/input/input_internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/ui/internal.h"

#include <raylib.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

namespace {

#if defined(RMP_TEST_X11)
constexpr bool X11_HERE = true;
#else
constexpr bool X11_HERE = false;
#endif

struct {
    int failures = 0;
} results;

void check(const bool ok, const std::string_view what) {
    std::printf("%s  %.*s\n", ok ? "ok  " : "FAIL", static_cast<int>(what.size()),
                what.data());
    if (!ok) ++results.failures;
}

// What the player on the other side heard. The dot says "file state".
struct {
    int down = 0;
    int up = 0;
    int polled_down = 0;
    int polled_up = 0;
    int held = 0;
    int clicks = 0; // of the object
    int plays = 0; // of the interface's button
    float wheel = 0;
    bool ui = false; // draw it
} heard;

class Room : public rmp::Scene {
public:
    void _ready() override {
        rmp::Object &card = spawn({ .position = { 40, 40 } });
        card.collider = rmp::rect({ 40, 40 });
        card.on_click([](rmp::Object &) { ++heard.clicks; });
    }
    void _input(const rmp::input::Event &event) override {
        if (event.just_pressed("act")) ++heard.down;
        if (event.just_released("act")) ++heard.up;
        heard.wheel += event.wheel();
    }
    void _update(float /*delta*/) override {
        if (rmp::input::just_pressed("act")) ++heard.polled_down;
        if (rmp::input::just_released("act")) ++heard.polled_up;
        if (rmp::input::pressed("act")) ++heard.held;
    }
    void _draw() override {
        if (!heard.ui) return;
        rmp::ui::begin();
        if (rmp::ui::button("Play")) ++heard.plays;
        rmp::ui::end();
    }
};

// One turn of the loop, src/rmp/app/app.cpp's order, with the events of the
// window read at the end of it as EndDrawing() does.
void frame() {
    rmp::input::detail::begin_frame();
    rmp::ui::detail::begin_frame();
    rmp::scenes::detail::update(1.0f / 60.0f);
    BeginDrawing();
    ClearBackground(BLACK);
    rmp::scenes::detail::draw();
    EndDrawing();
    rmp::ui::detail::end_frame();
    rmp::scenes::detail::apply_pending();
}

// The events sent since are read at the end of the first frame, heard in the
// second, and over in the third.
void frames(const int n = 3) {
    for (int i = 0; i < n; ++i) frame();
}

void reset() {
    const bool ui = heard.ui;
    heard = {};
    heard.ui = ui;
}

void key(const std::string &name) {
    x11_hand_key(name.c_str(), true);
    x11_hand_key(name.c_str(), false);
}

void button(const int which) {
    x11_hand_button(which, true);
    x11_hand_button(which, false);
}

void check_taps(const std::string &what, const int times) {
    check(heard.down == times, what + ": _input() hears each press");
    check(heard.up == times, what + ": and each release");
    check(heard.polled_down == 1, what + ": just_pressed() in the frame");
    check(heard.polled_up == 1, what + ": just_released() in it too");
    check(heard.held == 0, what + ": and it is held in none");
}

void play() {
    rmp::input::action("act", KEY_SPACE, MOUSE_BUTTON_LEFT);
    rmp::scenes::detail::start(std::make_unique<Room>());
    x11_hand_move(300, 200);
    frames();

    reset();
    key("space");
    frames();
    check_taps("a key", 1);

    reset();
    key("space");
    key("space");
    key("space");
    frames();
    check_taps("a key, three times in a frame", 3);

    reset();
    key("space");
    frame(); // read
    rmp::input::detail::begin_frame();
    check(GetKeyPressed() == KEY_SPACE, "raylib's own queue still has the key after us");

    reset();
    frames();
    button(1);
    frames();
    check_taps("a click", 1);

    reset();
    button(1);
    button(1);
    frames();
    check_taps("a double click in a frame", 2);

    reset();
    button(3);
    button(2);
    frames();
    check(heard.down == 0, "the other two buttons are not the left one");

    reset();
    x11_hand_button(1, true);
    frames(4);
    check(heard.down == 1 && heard.up == 0 && heard.held > 0,
          "a click that is held is one press");
    x11_hand_button(1, false);
    frames();
    check(heard.down == 1 && heard.up == 1, "and one release");

    reset();
    x11_hand_move(40, 40);
    frames();
    button(1);
    frames();
    check(heard.clicks == 1, "a click on an object is its on_click");

    reset();
    button(4);
    frames();
    check(heard.wheel > 0, "the wheel up is an event above 0");
    reset();
    button(5);
    frames();
    check(heard.wheel < 0, "and down, below it");

    // The interface: a click on its button, and Enter on it.
    heard.ui = true;
    frames();
    Clay_BoundingBox box{};
    check(rmp::ui::detail::bounds_of("Play", 0, 0, &box), "the button is on screen");
    x11_hand_move(static_cast<int>(box.x + box.width / 2),
                  static_cast<int>(box.y + box.height / 2));
    frames();
    reset();
    button(1);
    frames(4);
    check(heard.plays == 1, "a click on a button presses it, once");
    check(heard.down == 0, "and the game does not hear it");
    // This game plays with Space, so its HUD waits to be given the keys.
    x11_hand_move(5, 5);
    rmp::ui::focus("Play");
    frames();
    reset();
    key("Return");
    frames(4);
    check(heard.plays == 1, "Enter on it, the same");

    rmp::scenes::detail::shutdown();
}

} // namespace

int main() {
    const std::string title = "rmp input_tap_test";
    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(640, 360, title.c_str());
    if (!IsWindowReady()) {
        std::printf("FAIL  no window to press keys in\n");
        return 1;
    }
    // The window is on the server once its requests have been sent.
    PollInputEvents();
    if (x11_hand_open(title.c_str())) {
        play();
        x11_hand_close();
        std::printf("%s: %d failed\n", results.failures == 0 ? "PASS" : "FAILED",
                    results.failures);
    } else if (X11_HERE) {
        check(false, "the window is among the X server's");
    } else {
        std::printf("NOTHING SENT: this test presses keys through X11, and this build "
                    "has none\n");
    }
    rmp::ui::shutdown();
    rmp::input::detail::reset();
    CloseWindow();
    return results.failures == 0 ? 0 : 1;
}
