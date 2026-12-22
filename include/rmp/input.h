#pragma once
// ---------------------------------------------------------------------------
// rmp::input — named actions, and who gets to hear them.
//
// Two things raylib deliberately does not decide for you, and a game needs
// both on its first day.
//
//     rmp::input::action("jump", KEY_SPACE, KEY_W, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
//     if (rmp::input::just_pressed("jump")) player.jump();
//
// A name and as many bindings as you like. The TYPE of each one says which
// device it belongs to — raylib's KeyboardKey, MouseButton and GamepadButton
// are different enums in C++ — so the dispatch happens at compile time and
// passing anything else is a compile error that names the argument.
//
// And moving in eight directions, with keyboard, d-pad and stick at once, with
// no configuration at all:
//
//     player.velocity = rmp::input::vector() * speed;
//
// THE PART THAT IS NOT OBVIOUS is who gets to hear an action. A finger that
// presses a UI button must not also fire the gun underneath it, and that has to
// be true without anyone writing an `if`. So a query BY NAME is routed:
//
//     rmp::input::just_pressed("fire")   // silent while the UI wants the pointer
//     rmp::input::pressed(KEY_W)         // raw, exactly IsKeyDown, never routed
//
// The argument type says which of the two you asked for, and you can see it at
// the call site without going to look anything up.
//
// A scene or an object can also be TOLD, instead of asking every frame: its
// _input() is called with an Event when something is pressed or let go, and
// not at all when nothing is. Event, below, says who hears it.
// ---------------------------------------------------------------------------

#include <raylib.h>
#include <rmp/config.h>

#include <array>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>

namespace rmp::input {

// Where a binding comes from. One byte, because an action holds several and
// they are copied around by value.
enum class Device : uint8_t { KEY, MOUSE, PAD_BUTTON, PAD_AXIS };

// One key, one button or one half of a stick: what action() binds, and what
// just_pressed() says was pressed. `code` is raylib's own number for it, so a
// game that lets the player choose the keys keeps these three in its save.
struct Binding {
    Device device = Device::KEY; // which of the four `code` is a number of
    int16_t code = 0; // raylib's KeyboardKey, MouseButton, GamepadButton or GamepadAxis
    // Only for PAD_AXIS: which half of the stick counts. A stick reads -1..+1
    // and an action is a boolean, so "left" is the negative half of X.
    int8_t sign = 0;

    friend bool operator==(const Binding &, const Binding &) = default;
};

namespace detail {

using input::Binding;
using input::Device;

// One overload per raylib enum. This is the whole dispatch: there is no runtime
// tagging and no way to pass a MouseButton where a key was meant, because the
// types simply do not convert to one another in C++.
constexpr Binding to_binding(::KeyboardKey key) {
    return Binding{ Device::KEY, static_cast<int16_t>(key), 0 };
}
constexpr Binding to_binding(::MouseButton button) {
    return Binding{ Device::MOUSE, static_cast<int16_t>(button), 0 };
}
constexpr Binding to_binding(::GamepadButton button) {
    return Binding{ Device::PAD_BUTTON, static_cast<int16_t>(button), 0 };
}
// stick() has already produced one. Passing a Binding through unchanged is what
// lets the two spellings live in the same argument list.
constexpr Binding to_binding(Binding binding) { return binding; }

// Compiled once, in src/rmp/input/input.cpp.
void define(std::string_view name, std::initializer_list<Binding> bindings);

} // namespace detail

// Half of an analogue stick, as a binding. The one place you write something
// that is not a plain raylib constant:
//
//     rmp::input::action("left", KEY_A, rmp::input::stick(GAMEPAD_AXIS_LEFT_X, -1));
//
// `sign` is -1 or +1 and says which way counts. Anything else is clamped to
// those two, because a stick has two halves and there is no third thing to mean.
constexpr Binding stick(::GamepadAxis axis, int sign) {
    return Binding{ Device::PAD_AXIS, static_cast<int16_t>(axis),
                    static_cast<int8_t>(sign < 0 ? -1 : 1) };
}

// Define an action. At least one binding — an action with none is a mistake the
// compiler can catch, so it does.
//
// REGISTERING THE SAME NAME AGAIN REPLACES IT. It does not add to it. That is
// what makes calling these from a scene's _ready() safe when the player enters
// that scene twenty times, which is where they naturally get written.
template <class First, class... Rest>
void action(std::string_view name, First first, Rest... rest) {
    detail::define(name, { detail::to_binding(first), detail::to_binding(rest)... });
}

// ---------------------------------------------------------------------------
// Reading actions.
//
// BY NAME these are routed: they answer false whenever something above has
// taken the input. An action bound to a mouse button goes quiet while
// rmp::ui::wants_pointer(); one bound to a key goes quiet while
// rmp::ui::wants_keyboard(); and every action goes quiet in a scene that has
// another above it with input_below = false.
//
// Which means the canonical case is simply true:
//
//     if (rmp::input::just_pressed("fire")) shoot();   // not from a UI button
//
// instead of what it takes with raylib alone:
//
//     if (!rmp::ui::wants_pointer() && IsMouseButtonPressed(0)) shoot();
//
// An action is ONE boolean: held while any of its bindings is down, and the
// edges are that boolean's. Space held and W pressed on top of it is no second
// just_pressed("jump"), and Space let go while W is still down no
// just_released.
//
// A tap shorter than a frame is a tap all the same: just_pressed() and
// just_released() both say so, in the one frame it all happened in, and
// pressed() is already false. (On a gamepad, and on iOS, what is over before
// the frame looks was never seen.)
//
// An action nobody has defined answers false and says so once, rather than
// every frame for the rest of the run.
// ---------------------------------------------------------------------------

bool pressed(std::string_view name); // held down
bool just_pressed(std::string_view name); // the frame it goes down
bool just_released(std::string_view name); // the frame it comes up

// BY DEVICE these are raw: exactly IsKeyDown and friends, never routed, for
// when you want to know regardless of who else is listening.
bool pressed(::KeyboardKey key);
bool pressed(::MouseButton button);
bool pressed(::GamepadButton button);
bool just_pressed(::KeyboardKey key);
bool just_pressed(::MouseButton button);
bool just_pressed(::GamepadButton button);
bool just_released(::KeyboardKey key);
bool just_released(::MouseButton button);
bool just_released(::GamepadButton button);

// Whatever was pressed this frame, or nothing: a key, a mouse button, a gamepad
// button or a stick pushed past its dead zone. Routed like an action, so the
// click on a "Cancel" button is not the answer. The two screens it is for:
//
//     if (rmp::input::just_pressed()) start();       // "press any key"
//
//     if (const auto chosen = rmp::input::just_pressed())
//         rmp::input::action("jump", *chosen);       // "press the new key"
std::optional<Binding> just_pressed();

// Is the player on the gamepad? True once a button or a stick of it moves, and
// false again at the first key, click, turn of the wheel or move of the mouse:
// which of the two pictures to draw beside "Jump".
bool using_gamepad();

// The raw position of an analogue axis, -1..+1, with the dead zone applied. A
// stick that reports past its end reads its end, and one that reports
// something that is not a number reads 0.
float axis_value(::GamepadAxis which);

// ---------------------------------------------------------------------------
// Directions
// ---------------------------------------------------------------------------

// -1, 0 or +1 from two actions, or the analogue value when a stick is what is
// moving them. `negative` and `positive` pressed at once gives 0, which is what
// a player mashing both keys expects.
float axis(std::string_view negative, std::string_view positive);

// A direction from four actions, NORMALISED — so going diagonally is not 41 %
// faster than going straight. That is the single most common bug in 2D movement
// code and it costs one line here instead of being everybody's to remember.
//
// +Y is DOWN, matching raylib's screen coordinates and rmp::Object::position,
// so "up" gives a negative Y and nothing has to be flipped on the way out.
Vector2 vector(std::string_view left, std::string_view right, std::string_view up,
               std::string_view down);

// The movement every game starts with, already bound: axis() is
// axis("move_left", "move_right"), and vector() is vector("move_left",
// "move_right", "move_up", "move_down"). A game that never calls action()
// moves with the keyboard, a d-pad and a stick at once, because these come
// defined out of the box:
//
//     move_left   KEY_A, KEY_LEFT        d-pad left    left stick -X
//     move_right  KEY_D, KEY_RIGHT       d-pad right   left stick +X
//     move_up     KEY_W, KEY_UP          d-pad up      left stick -Y
//     move_down   KEY_S, KEY_DOWN        d-pad down    left stick +Y
//     ui_accept   KEY_ENTER, KEY_SPACE   bottom face button
//     ui_cancel   KEY_ESCAPE             right face button
//
// They are ordinary actions: action("move_left", ...) replaces one, and
// axis() and vector() read what it was given from then on.
float axis();
Vector2 vector();

// ---------------------------------------------------------------------------
// The pointer
//
// Mouse and finger are the same pointer, which is what lets the same code work
// on every target without an #ifdef.
// ---------------------------------------------------------------------------

Vector2 pointer_screen(); // in pixels, top-left origin
// In WORLD units, through the current scene's camera -- what you compare an
// object's position with -- and so through [window] stretch as well: on a
// letterboxed window, a pointer on a bar is outside the world. Same as
// pointer_screen() while the camera is where it starts AND the window is the
// design size -- under NONE too, a bigger window puts the design's middle in
// its middle -- and in a game with no scenes (RMP_ENTRY_POINT), which has no
// camera to go through.
Vector2 pointer();
Vector2 pointer_delta(); // how far it moved since the last frame, in pixels
// The left mouse button, which a touch presses too: held, the frame it goes
// down, the frame it comes up. Raw like pressed(MOUSE_BUTTON_LEFT), never routed.
bool pointer_down();
bool pointer_pressed();
bool pointer_released();
// How far the wheel turned this frame, in notches: up is positive, 0 is not at
// all, and a touchpad gives fractions. 0 too while something above has the
// pointer, so a list that scrolls does not zoom the camera with it; raylib's
// GetMouseWheelMove() is the one that never asks.
//
//     camera.zoom *= 1 + 0.1f * rmp::input::wheel();
float wheel();

// ---------------------------------------------------------------------------
// Being told: _input()
//
// A scene and an object have a hook that is called when something happens, and
// only then:
//
//     void _input(const rmp::input::Event &event) override {
//         if (event.just_pressed("jump") && on_floor) velocity.y = -600;
//     }
//
// One call for each key, button, half of a stick or turn of the wheel, before
// the frame's _update(), in the order the keys went down. What is held --
// walking, aiming -- is not an event: that is vector() and pressed(), in
// _update(). Nor is the mouse moving.
//
// WHO HEARS IT, from the front of the screen to the back: rmp::ui first, which
// keeps a press on one of its controls, or typed into a text field, and then
// nobody else hears that press or its release; the objects of the top scene,
// the one drawn last first; that scene; and, only while it has input_below, the
// scenes below in the same order. consume() stops it where it is. A scene that
// is not being updated hears nothing.
//
// It says the same as the functions above do in _update(), and either is a
// fine place for a jump: a press seen here is a just_pressed() there. A game
// with no scenes (RMP_ENTRY_POINT) has only those.
// ---------------------------------------------------------------------------

namespace detail {
class Delivery;
} // namespace detail

// One press or one release. It is good for the call it came in, and cannot be
// copied out of it.
class Event {
public:
    ~Event() = default;
    Event(const Event &) = delete;
    Event &operator=(const Event &) = delete;

    // Did this one start the action, or end it? As just_pressed("jump") says
    // it: Space going down while W holds the same jump starts nothing.
    [[nodiscard]] bool just_pressed(std::string_view name) const;
    [[nodiscard]] bool just_released(std::string_view name) const;

    // Is it this key or this button, going down or coming up?
    [[nodiscard]] bool just_pressed(::KeyboardKey key) const;
    [[nodiscard]] bool just_pressed(::MouseButton button) const;
    [[nodiscard]] bool just_pressed(::GamepadButton button) const;
    [[nodiscard]] bool just_released(::KeyboardKey key) const;
    [[nodiscard]] bool just_released(::MouseButton button) const;
    [[nodiscard]] bool just_released(::GamepadButton button) const;

    // What went down, whatever it is, or nothing when this is a release or the
    // wheel: just_pressed() above, for "press any key" and "press the new key".
    [[nodiscard]] std::optional<Binding> just_pressed() const;

    // How far the wheel turned, up positive, or 0 when this is not the wheel.
    [[nodiscard]] float wheel() const { return _wheel; }

    // Nobody after this one hears it: the card on top takes the click, and the
    // one under it never knows. It is about _input() alone -- on_click and what
    // _update() asks answer as they always do.
    void consume() const { _consumed = true; }

private:
    friend class detail::Delivery; // src/rmp/input/input_internal.h
    Event(const Binding &what, bool down, float wheel)
        : _what(what), _wheel(wheel), _down(down) {}

    [[nodiscard]] bool was_consumed() const { return _consumed; }

    Binding _what;
    float _wheel = 0;
    bool _down = false;
    mutable bool _consumed = false;
};

// ---------------------------------------------------------------------------
// Escape hatches
//
// These exist because "I want to decide for myself" is a real answer.
// rmp::ui::wants_pointer() and rmp::ui::wants_keyboard() are the UI's half of
// what consumed_pointer() and consumed_keyboard() answer.
// ---------------------------------------------------------------------------

// The dead zone below which a stick reads as zero. From [input] deadzone in
// rmp.toml; set it here to change it at runtime, clamped to
// 0..0.95 so a slider cannot switch the sticks off. NaN changes nothing, and
// is said once.
float deadzone();
void set_deadzone(float value);

// Is anything above the caller holding the input? Useful for drawing a
// different cursor, or for code that wants the reason rather than the answer.
bool consumed_pointer();
bool consumed_keyboard();

namespace detail {

// Sample every device, once, at the top of the frame. The rmp::app runner
// calls it before the frame hook, for RMP_GAME and RMP_ENTRY_POINT alike, so
// that two scenes in the same frame cannot disagree about what is held down.
// Calling it a second time in a frame loses that frame's presses.
void begin_frame();

// Whether the layer being updated can be reached by input at all. rmp::app
// drives it from Scene::input_below; it resets to true at every frame boundary.
void set_layer_input(bool reachable);
bool layer_input();

// Everything the framework knows about the devices this frame. It is one
// struct, and the whole of the test seam: a headless test writes one of these
// and every function above answers from it.
struct DeviceState {
    static constexpr int KEYS = 512;
    static constexpr int MOUSE_BUTTONS = 8;
    static constexpr int PAD_BUTTONS = 18;
    static constexpr int AXES = 6;

    std::array<bool, KEYS> keys{};
    std::array<bool, MOUSE_BUTTONS> mouse{};
    std::array<bool, PAD_BUTTONS> pad{};
    std::array<float, AXES> axes{};
    Vector2 pointer = { 0, 0 };

    // What happened since the sample before, emptied before each one: how far
    // the wheel turned, the keys that went down, in order, and how many times
    // each mouse button did. What is down now cannot show a press that is
    // already over; these can.
    static constexpr int QUEUE = 16;
    float wheel = 0;
    std::array<int16_t, QUEUE> queue{};
    int queued = 0;
    std::array<uint8_t, MOUSE_BUTTONS> clicks{};
};

// The provider. Replace it and there is no raylib underneath any more, which is
// what makes tests/input_test.cpp possible with no window and no devices.
using SampleFn = void (*)(DeviceState &out);
void set_sample_provider(SampleFn fn);
void sample_with_raylib(DeviceState &out);

// Forget every action and every device reading. Tests use it between cases; the
// framework uses it on the way out.
void reset();

} // namespace detail

} // namespace rmp::input
