// ===========================================================================
// rmp::input — see include/rmp/input.h.
//
// Three things live here and only the first is obvious:
//
//   1. a table of named actions and their bindings;
//   2. ONE sample of the devices per frame, so that two scenes in the same
//      frame cannot disagree about what is held down;
//   3. the routing rule — a query by name answers false when something above
//      the caller has taken the input;
//   4. what changed between two samples, in order, which is what _input() is
//      handed (input_internal.h) and what a tap shorter than a frame is.
//
// The third is the whole reason this file exists rather than everybody calling
// IsKeyDown. It is also the reason every device read goes through a provider:
// with it replaced there is no raylib underneath, which is what lets
// tests/input_test.cpp check all of this with no window and no devices.
// ===========================================================================

#include <rmp/input.h>
#include <rmp/generated/input.h>

#include "input_internal.h"

#include "../internal.h"
#include "../ui/ui_internal.h" // note_game_keys(), and the keys it is about

#include <rmp/scene.h> // Scene::current().camera, for pointer() in world units
#include <rmp/ui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace rmp::input {

using detail::DeviceState;

namespace {

constexpr int MAX_BINDINGS = 8;

struct Action {
    std::string name;
    std::array<Binding, MAX_BINDINGS> bindings{};
    int count = 0;
    // One of the bindings is a key the interface navigates with: reading
    // this action is a game being played. Worked out when it is defined, so
    // a read costs one bool.
    bool ui_keys = false;
};

// The file's state, one struct per concern; the dot says "file state", and a
// group cannot collide with deadzone(), layer_input() or a parameter.

// The actions defined so far, and whether the factory ones are among them.
struct {
    std::vector<Action> actions;
    bool factory_installed = false;
} registry;

// Two frames of device state. `just_pressed` is the difference between them,
// which is why sampling has to happen exactly once per frame: sample twice and
// the edge disappears between the two reads.
struct {
    DeviceState now;
    DeviceState before;
    bool have_previous = false;
    detail::SampleFn sample = detail::sample_with_raylib;
} frames;

// One thing that happened between the two: a key, a button or half a stick that
// went down or came up, or the wheel, whose `what` is no key. `value` is
// where that leaves the stick, or how far the wheel turned.
struct Change {
    Binding what;
    float value = 0;
    bool down = false;
    bool wheel = false;
};

// The frame's, in the order they are handed out.
struct {
    std::vector<Change> list;
    // Something went down and up, or up and down, inside the frame: `before`
    // and `now` do not show it, so an edge is looked for in the list.
    bool hidden = false;
    // The devices as they were just before the one being handed out.
    DeviceState at;
    // The presses the interface kept, whose releases it keeps too.
    std::vector<Binding> kept;
} changes;

// Which of the two the player's hands are on: using_gamepad().
struct {
    bool gamepad = false;
} hands;

// The presses raylib had counted at the last sample, by button.
struct {
    std::array<unsigned int, DeviceState::MOUSE_BUTTONS> clicks{};
} counted;

// How it is read: the stick's dead zone, and whether the layer being updated
// can reach the input at all.
struct {
    float deadzone = RMP_INPUT_DEADZONE;
    bool layer_input = true;
} reading;

// One warning per unknown name for the life of the run. The alternative is
// sixty lines a second, which is the same as no warning at all.

// Is this binding one of the keys, buttons or sticks the interface navigates
// with (rmp::ui::detail::UI_KEYS and the two pad lists)? A game that reads one
// is being played, and its HUD waits for Tab rather than taking Space: see
// FrameOptions::focus_first. The pointer is never one of them.
bool navigates_ui(const Binding &binding) {
    const auto listed = [&binding](const auto &list) {
        return std::any_of(list.begin(), list.end(), [&binding](auto item) {
            return static_cast<int>(item) == binding.code;
        });
    };
    switch (binding.device) {
        case Device::KEY:
            return listed(rmp::ui::detail::UI_KEYS);
        case Device::PAD_BUTTON:
            return listed(rmp::ui::detail::UI_PAD_BUTTONS);
        case Device::PAD_AXIS:
            return listed(rmp::ui::detail::UI_PAD_AXES);
        case Device::MOUSE:
            return false;
    }
    return false;
}

// The game asked about one of them: rmp::ui is told, whatever the answer --
// a read that something above consumed is still the game reading it, and a
// binding that answered first does not make the others unread. A HUD the
// player has walked into with Tab takes the keys (wants_keyboard()), and the
// game reading them all the same is what keeps it a game being played.
void note_read(const bool touches_ui) {
    if (touches_ui) rmp::ui::detail::note_game_keys();
}

std::span<const Binding> bindings_of(const Action &action) {
    return std::span(action.bindings).first(static_cast<std::size_t>(action.count));
}

Action *find(std::string_view name) {
    for (Action &action : registry.actions) {
        if (action.name == name) return &action;
    }
    return nullptr;
}

// Is `binding`'s device currently being listened to by something above us?
//
// The pointer and the keyboard are asked separately because they are taken
// separately: a text field holds the keyboard while the mouse is free, and a
// hovered button holds the pointer while the keyboard is free. Gamepad buttons
// follow the keyboard, because that is what the UI's focus navigation uses —
// a d-pad press that moves the selection must not also move the player.
bool consumed(const Binding &binding) {
    if (!reading.layer_input) return true;
    if (binding.device == Device::MOUSE) return rmp::ui::wants_pointer();
    return rmp::ui::wants_keyboard();
}

bool in_range(int value, int limit) { return value >= 0 && value < limit; }

// Is this binding down, in the given frame of device state? Analogue axes count
// as down once they are past the dead zone on the half the binding named.
bool binding_down(const Binding &binding, const DeviceState &state) {
    switch (binding.device) {
        case Device::KEY:
            return in_range(binding.code, DeviceState::KEYS) && state.keys[binding.code];
        case Device::MOUSE:
            return in_range(binding.code, DeviceState::MOUSE_BUTTONS) &&
                state.mouse[binding.code];
        case Device::PAD_BUTTON:
            return in_range(binding.code, DeviceState::PAD_BUTTONS) &&
                state.pad[binding.code];
        case Device::PAD_AXIS: {
            if (!in_range(binding.code, DeviceState::AXES)) return false;
            const float value = state.axes[binding.code];
            if (std::fabs(value) < reading.deadzone) return false;
            return binding.sign < 0 ? value < 0.0f : value > 0.0f;
        }
    }
    return false;
}

// How far this binding is pushed, 0..1. A key is all or nothing; a stick is
// analogue, rescaled so that the dead zone is the new zero — without that
// rescale the stick jumps from 0 to `deadzone` the moment it wakes up.
float binding_amount(const Binding &binding, const DeviceState &state) {
    if (binding.device != Device::PAD_AXIS) {
        return binding_down(binding, state) ? 1.0f : 0.0f;
    }
    if (!in_range(binding.code, DeviceState::AXES)) return 0.0f;
    const float raw = state.axes[binding.code];
    const float magnitude = std::fabs(raw);
    if (magnitude < reading.deadzone) return 0.0f;
    const bool right_half = binding.sign < 0 ? raw < 0.0f : raw > 0.0f;
    if (!right_half) return 0.0f;
    const float span = 1.0f - reading.deadzone;
    return span <= 0.0f ? 1.0f : (magnitude - reading.deadzone) / span;
}

enum class Edge { HELD, DOWN, UP };

// A trigger at rest reads -1 on most gamepads, so of its two halves only the
// one that is pulled is something happening.
bool rests_at_its_end(const int axis, const int sign) {
    return sign < 0 &&
        (axis == GAMEPAD_AXIS_LEFT_TRIGGER || axis == GAMEPAD_AXIS_RIGHT_TRIGGER);
}

// `state` with the change made.
void apply(const Change &change, DeviceState &state) {
    if (change.wheel) return;
    switch (change.what.device) {
        case Device::KEY:
            state.keys[change.what.code] = change.down;
            return;
        case Device::MOUSE:
            state.mouse[change.what.code] = change.down;
            return;
        case Device::PAD_BUTTON:
            state.pad[change.what.code] = change.down;
            return;
        case Device::PAD_AXIS:
            state.axes[change.what.code] = change.value;
            return;
    }
}

void record(const Change &change) {
    const auto same = [&change](const Change &other) {
        return !other.wheel && other.what == change.what;
    };
    // The same key twice in a frame is one the state cannot show.
    changes.hidden = changes.hidden || std::ranges::any_of(changes.list, same);
    changes.list.push_back(change);
    apply(change, changes.at);
}

void record(const Device device, const int code, const bool down) {
    record(
        Change{ .what = Binding{ device, static_cast<int16_t>(code), 0 }, .down = down });
}

// A press raylib counted. The state may not show it, and what was down when it
// came had come up first.
void record_press(const Device device, const int code) {
    if (binding_down(Binding{ device, static_cast<int16_t>(code), 0 }, changes.at))
        record(device, code, false);
    record(device, code, true);
}

// The buttons that went `down` since, or came up, by what the state shows.
template <std::size_t N>
void record_buttons(const Device device, const std::array<bool, N> &was,
                    const std::array<bool, N> &now, const bool down) {
    if (was == now) return;
    for (std::size_t i = 0; i < N; ++i) {
        if (was[i] != now[i] && now[i] == down) record(device, static_cast<int>(i), down);
    }
}

// The halves of a stick that crossed its dead zone, the same way.
void record_stick(const int axis, const float value, const bool down) {
    for (const int sign : { -1, 1 }) {
        if (rests_at_its_end(axis, sign)) continue;
        const Binding half{ Device::PAD_AXIS, static_cast<int16_t>(axis),
                            static_cast<int8_t>(sign) };
        const bool is = std::fabs(value) >= reading.deadzone &&
            (sign < 0 ? value < 0.0f : value > 0.0f);
        if (is == binding_down(half, changes.at) || is != down) continue;
        const Binding other = stick(static_cast<::GamepadAxis>(axis), -sign);
        if (down && binding_down(other, changes.at) && !rests_at_its_end(axis, -sign)) {
            // From one end to the other in a frame: the half it left comes up first.
            record(Change{ .what = other });
        }
        record(Change{ .what = half, .value = is ? value : 0.0f, .down = is });
    }
}

// What happened between `before` and `now`: the keys raylib saw go down, in
// their order, the clicks, and then what the state shows by itself. What went
// down comes before what came up, so letting go of one key of an action while
// another of it goes down leaves the action held throughout -- which is what
// the two states say of it, and just_pressed() with them.
void work_out_changes() {
    changes.list.clear();
    changes.hidden = false;
    const DeviceState &now = frames.now;
    // Almost every frame of a game.
    if (now.queued == 0 && now.wheel == 0 && now.clicks == decltype(now.clicks){} &&
        now.keys == frames.before.keys && now.mouse == frames.before.mouse &&
        now.pad == frames.before.pad && now.axes == frames.before.axes)
        return;
    changes.at = frames.before;
    for (int i = 0; i < now.queued; ++i) {
        const int key = now.queue[static_cast<std::size_t>(i)];
        if (key > 0 && key < DeviceState::KEYS) record_press(Device::KEY, key);
    }
    for (int button = 0; button < DeviceState::MOUSE_BUTTONS; ++button) {
        for (int n = now.clicks[static_cast<std::size_t>(button)]; n > 0; --n)
            record_press(Device::MOUSE, button);
    }
    for (const bool down : { true, false }) {
        record_buttons(Device::KEY, changes.at.keys, now.keys, down);
        record_buttons(Device::MOUSE, changes.at.mouse, now.mouse, down);
        record_buttons(Device::PAD_BUTTON, changes.at.pad, now.pad, down);
        for (int axis = 0; axis < DeviceState::AXES; ++axis)
            record_stick(axis, now.axes[static_cast<std::size_t>(axis)], down);
    }
    if (now.wheel != 0) {
        changes.list.push_back(
            Change{ .what = Binding{ .code = -1 }, .value = now.wheel, .wheel = true });
    }
    changes.at = frames.before;
}

// The mouse moved because a hand moved it, and not because the desk shook.
constexpr float MOUSE_IS_MOVED = 4.0f; // pixels in a frame

void see_whose_hands() {
    for (const Change &change : changes.list) {
        hands.gamepad = !change.wheel &&
            (change.what.device == Device::PAD_BUTTON ||
             change.what.device == Device::PAD_AXIS);
    }
    if (std::fabs(frames.now.pointer.x - frames.before.pointer.x) >= MOUSE_IS_MOVED ||
        std::fabs(frames.now.pointer.y - frames.before.pointer.y) >= MOUSE_IS_MOVED)
        hands.gamepad = false;
}

// Whether one of `bindings` changed twice in the frame, which the two states cannot
// show and only the list does -- of what it happened to, and of nothing else: a
// key tapped beside a stick that went from one end to the other had the action on
// the stick let go and pressed again, one half after the other in the list.
// `out`: the ones that are not asked, because something above took them.
template <class Out>
bool hides_an_edge(const std::span<const Binding> bindings, const Out &out) {
    if (!changes.hidden) return false; // almost every frame of a game
    return std::ranges::any_of(bindings, [&out](const Binding &binding) {
        return !out(binding) &&
            std::ranges::count_if(changes.list, [&binding](const Change &change) {
                return !change.wheel && change.what == binding;
            }) > 1;
    });
}

// The edges of a boolean that is true while any of `bindings` is down, in a
// frame whose list hides one. `routed`: the ones something above took are out.
bool edge_in_changes(const std::span<const Binding> bindings, const bool routed,
                     const Edge edge) {
    std::array<bool, MAX_BINDINGS> down{};
    std::array<bool, MAX_BINDINGS> out{};
    for (std::size_t i = 0; i < bindings.size(); ++i) {
        out[i] = routed && consumed(bindings[i]);
        down[i] = !out[i] && binding_down(bindings[i], frames.before);
    }
    const auto any = [&down] { return std::ranges::find(down, true) != down.end(); };
    for (const Change &change : changes.list) {
        if (change.wheel) continue;
        const bool before = any();
        for (std::size_t i = 0; i < bindings.size(); ++i) {
            if (!out[i] && bindings[i] == change.what) down[i] = change.down;
        }
        if (edge == Edge::DOWN ? any() && !before : !any() && before) return true;
    }
    return false;
}

void report_unknown(const std::string_view name) {
    // Once per name: "jump" and "fire" misspelt are two mistakes, and each gets
    // its line; the same one sixty times a second gets one. Keyed by the whole
    // name, a NUL in it included -- as a C string, two names that differ past
    // one were one mistake -- and printed up to it.
    const std::string key(name);
    RMP_REPORT_ONCE_KEYED(name,
                          "INPUT: no action called \"%s\". Define it with "
                          "rmp::input::action(\"%s\", KEY_...); until then it reads "
                          "as false.",
                          key.c_str(), key.c_str());
}

// What an action's edge is asked with: found, noted as read, and said once when
// nobody defined it.
template <class Answer> bool ask(const std::string_view name, const Answer &answer) {
    const Action *action = find(name);
    if (action == nullptr) {
        report_unknown(name);
        return false;
    }
    note_read(action->ui_keys);
    return answer(*action);
}

bool edge_of(const Action &action, const Edge edge) {
    if (edge != Edge::HELD && hides_an_edge(bindings_of(action), consumed))
        return edge_in_changes(bindings_of(action), true, edge);

    // An action is a boolean -- held while any of its bindings is down -- and
    // its edges are the edges of THAT, not of each binding: Space held and W
    // pressed on top of it is no second jump, and Space let go while W is
    // still down is no release of an action that is still held.
    bool now = false;
    bool before = false;
    for (const Binding &binding : bindings_of(action)) {
        if (consumed(binding)) continue;
        now = now || binding_down(binding, frames.now);
        before = before || (frames.have_previous && binding_down(binding, frames.before));
    }
    switch (edge) {
        case Edge::HELD:
            return now;
        case Edge::DOWN:
            return now && !before;
        case Edge::UP:
            return !now && before;
    }
    return false;
}

bool action_state(const std::string_view name, const Edge edge) {
    return ask(name, [edge](const Action &action) { return edge_of(action, edge); });
}

// How far an action is pushed, 0..1, taking the strongest of its bindings. A
// key and a stick on the same action means the key wins whenever it is down,
// which is what someone pressing both expects.
float action_amount(std::string_view name) {
    const Action *action = find(name);
    if (action == nullptr) {
        // The same rule as action_state(), and for a sharper reason: this is
        // the path axis() and vector() take, and a stick that never moves says
        // nothing at all on its own. Once per name -- vector() asks for four --
        // keyed as action_state() keys it.
        const std::string key(name);
        RMP_REPORT_ONCE_KEYED(name,
                              "INPUT: no action called \"%s\". Define it with "
                              "rmp::input::action(\"%s\", KEY_...); until then it reads "
                              "as 0.",
                              key.c_str(), key.c_str());
        return 0.0f;
    }
    note_read(action->ui_keys);
    float best = 0.0f;
    for (int i = 0; i < action->count; ++i) {
        const Binding &binding = action->bindings[i];
        if (consumed(binding)) continue;
        const float amount = binding_amount(binding, frames.now);
        if (amount > best) best = amount;
    }
    return best;
}

bool raw_down(Device device, int code, const DeviceState &state) {
    return binding_down(Binding{ device, static_cast<int16_t>(code), 0 }, state);
}

bool raw_edge(Device device, int code, Edge edge) {
    const Binding binding{ device, static_cast<int16_t>(code), 0 };
    note_read(navigates_ui(binding));
    if (changes.hidden && edge != Edge::HELD)
        return edge_in_changes(std::span(&binding, 1), false, edge);
    const bool now = raw_down(device, code, frames.now);
    const bool before = frames.have_previous && raw_down(device, code, frames.before);
    switch (edge) {
        case Edge::HELD:
            return now;
        case Edge::DOWN:
            return now && !before;
        case Edge::UP:
            return !now && before;
    }
    return false;
}

// What a device said, as numbers the rest of this file can read. A driver --
// or a seam -- can hand over a stick that is not a number, or far past its
// -1..1, and a pointer that is not one either: a NaN there was a NaN
// vector(), and a stick at 4 an axis() of 4.75. Conditions of the machine, so
// nothing is said: a stick that says nothing is at rest, one past its end is
// at its end, and a pointer coordinate that is not a number is where the
// pointer was -- and one past 2^24 pixels, where a float stops counting every
// pixel and no window reaches, is held there, so the delta between two of
// them is a number too.
constexpr float POINTER_LIMIT = 16777216.0f; // 2^24

void keep_readable(DeviceState &now, const DeviceState &before) {
    for (float &axis : now.axes) {
        axis = std::isnan(axis) ? 0.0f : std::clamp(axis, -1.0f, 1.0f);
    }
    const auto coordinate = [](const float v, const float was) {
        return std::isnan(v) ? was : std::clamp(v, -POINTER_LIMIT, POINTER_LIMIT);
    };
    now.pointer = Vector2{ coordinate(now.pointer.x, before.pointer.x),
                           coordinate(now.pointer.y, before.pointer.y) };
    now.wheel = coordinate(now.wheel, 0.0f);
    now.queued = std::clamp(now.queued, 0, DeviceState::QUEUE);
}

// The actions that exist before anyone defines anything, so that vector() with
// no arguments is a whole eight-direction movement scheme. They are ordinary
// actions: redefining any of them replaces it like any other.
void install_factory_actions() {
    action("move_left", KEY_A, KEY_LEFT, GAMEPAD_BUTTON_LEFT_FACE_LEFT,
           stick(GAMEPAD_AXIS_LEFT_X, -1));
    action("move_right", KEY_D, KEY_RIGHT, GAMEPAD_BUTTON_LEFT_FACE_RIGHT,
           stick(GAMEPAD_AXIS_LEFT_X, 1));
    action("move_up", KEY_W, KEY_UP, GAMEPAD_BUTTON_LEFT_FACE_UP,
           stick(GAMEPAD_AXIS_LEFT_Y, -1));
    action("move_down", KEY_S, KEY_DOWN, GAMEPAD_BUTTON_LEFT_FACE_DOWN,
           stick(GAMEPAD_AXIS_LEFT_Y, 1));
    action("ui_accept", KEY_ENTER, KEY_SPACE, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
    action("ui_cancel", KEY_ESCAPE, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
}

void ensure_factory() {
    if (registry.factory_installed) return;
    registry.factory_installed = true;
    install_factory_actions();
}

} // namespace

// ---------------------------------------------------------------------------

namespace detail {

void define(std::string_view name, std::initializer_list<Binding> bindings) {
    ensure_factory();
    int count = static_cast<int>(bindings.size());
    if (count > MAX_BINDINGS) {
        // A mistake in the game, and one a scene's _ready() makes every time
        // the scene is entered: said once per action, keyed by all of its name.
        const std::string key(name);
        RMP_REPORT_ONCE_KEYED(name,
                              "INPUT: \"%s\" was given %d bindings and the limit is %d; "
                              "the extra ones are ignored.",
                              key.c_str(), count, MAX_BINDINGS);
        count = MAX_BINDINGS;
    }

    Action *existing = find(name);
    // Replace, never accumulate. This is what makes it safe to call from a
    // scene's _ready() when the player enters that scene twenty times.
    Action &slot = existing != nullptr ? *existing : registry.actions.emplace_back();
    slot.name.assign(name);
    slot.count = count;
    slot.ui_keys = false;
    int i = 0;
    for (const Binding &binding : bindings) {
        if (i == count) break;
        // A Binding a game kept in a save, or wrote by hand, with the sign that
        // only a stick has.
        Binding &kept = slot.bindings[i++];
        kept = binding;
        kept.sign = binding.device != Device::PAD_AXIS ? int8_t{ 0 }
            : binding.sign < 0                         ? int8_t{ -1 }
                                                       : int8_t{ 1 };
        slot.ui_keys = slot.ui_keys || navigates_ui(binding);
    }
}

void sample_with_raylib(DeviceState &out) {
    for (int key = 0; key < DeviceState::KEYS; ++key) {
        out.keys[key] = IsKeyDown(key);
    }
    for (int button = 0; button < DeviceState::MOUSE_BUTTONS; ++button) {
        out.mouse[button] = IsMouseButtonDown(button);
    }
    // Gamepad 0 only, deliberately: local multiplayer is a real feature and a
    // bigger one than a second index, so it waits for a game that needs it
    // rather than being half-there.
    const bool pad = IsGamepadAvailable(0);
    for (int button = 0; button < DeviceState::PAD_BUTTONS; ++button) {
        out.pad[button] = pad && IsGamepadButtonDown(0, button);
    }
    for (int axis = 0; axis < DeviceState::AXES; ++axis) {
        out.axes[axis] = pad ? GetGamepadAxisMovement(0, axis) : 0.0f;
    }
    // Touch and mouse are the same pointer, which is what lets the same code
    // work on all seventeen targets with no #ifdef. raylib already maps the
    // first touch onto the mouse, so this is one call and not two.
    out.pointer = GetMousePosition();
    out.wheel = GetMouseWheelMove();
#if !defined(PLATFORM_IOS) // see key_went_down()
    for (; out.queued < DeviceState::QUEUE; ++out.queued) {
        const int key = GetKeyPressedAt(out.queued);
        if (key == 0) break;
        out.queue[static_cast<std::size_t>(out.queued)] = static_cast<int16_t>(key);
    }
#endif
    for (int button = 0; button < DeviceState::MOUSE_BUTTONS; ++button) {
        const auto i = static_cast<std::size_t>(button);
        const unsigned int count = mouse_press_count(button);
        // Fewer than there were: another window, counting from 0.
        const unsigned int since =
            count < counted.clicks[i] ? 0 : count - counted.clicks[i];
        out.clicks[i] = static_cast<uint8_t>(std::min(since, 255U));
        counted.clicks[i] = count;
    }
}

bool key_went_down([[maybe_unused]] const int key) {
#if !defined(PLATFORM_IOS)
    // iOS links a prebuilt raylib, without our patches.
    for (int i = 0;; ++i) {
        const int queued = GetKeyPressedAt(i);
        if (queued == 0) return false;
        if (queued == key) return true;
    }
#else
    return false;
#endif
}

unsigned int mouse_press_count([[maybe_unused]] const int button) {
#if !defined(PLATFORM_IOS)
    return GetMouseButtonPressCount(button);
#else
    return 0;
#endif
}

void set_sample_provider(SampleFn fn) {
    frames.sample = fn != nullptr ? fn : sample_with_raylib;
}

void begin_frame() {
    ensure_factory();
    const bool first = !frames.have_previous;
    frames.before = frames.now;
    reading.layer_input = true;
    // Of the frame that ended, not of the one that begins.
    frames.now.wheel = 0;
    frames.now.queued = 0;
    frames.now.clicks = {};
    frames.sample(frames.now);
    keep_readable(frames.now, frames.before);
    // What the last frame read of the interface's keys was that frame's. The
    // scene stack takes the note around each scene's update; a game without
    // scenes is judged on the frame's own reads, and a frame the UI did not
    // run in has nobody else to forget them.
    (void)rmp::ui::detail::take_game_keys();

    // THE FIRST FRAME HAS NO EDGES, and it takes a line to say so. Without it
    // the previous frame is a zeroed struct, so anything already held when the
    // game launches — a key, a mouse button, a stick — reads as just_pressed on
    // frame one and fires whatever it is bound to. The pointer has the same
    // problem in a more visible form: its delta would be the whole distance
    // from the origin to wherever the cursor happens to be.
    //
    // Copying the fresh sample backwards is the whole fix: frame one compares
    // against itself, so nothing changed, which is the truth.
    if (first) {
        frames.before = frames.now;
        frames.now.wheel = 0;
        frames.now.queued = 0;
        frames.now.clicks = {};
        frames.have_previous = true;
    }
    work_out_changes();
    see_whose_hands();
}

// ---------------------------------------------------------------------------
// The frame's changes, one at a time (input_internal.h)
// ---------------------------------------------------------------------------

std::size_t Delivery::count() { return changes.list.size(); }

Delivery::Delivery(const std::size_t index)
    : _index(index),
      _event(changes.list[index].what, changes.list[index].down,
             changes.list[index].wheel ? changes.list[index].value : 0.0f) {
    const Change &change = changes.list[index];
    if (change.wheel) {
        _kept = rmp::ui::wants_pointer();
        return;
    }
    // A press goes to the interface or to the game, and its release after it:
    // a finger that comes up over a button has not pressed the button, and one
    // that came down on it is not the game's when it slides off.
    const auto held = std::ranges::find(changes.kept, change.what);
    const bool was_kept = held != changes.kept.end();
    if (change.down) {
        _kept = change.what.device == Device::MOUSE ? rmp::ui::wants_pointer()
                                                    : rmp::ui::wants_keyboard();
        if (_kept && !was_kept) changes.kept.push_back(change.what);
        if (!_kept && was_kept) changes.kept.erase(held);
    } else {
        _kept = was_kept;
        if (was_kept) changes.kept.erase(held);
    }
}

Delivery::~Delivery() {
    RMP_INVARIANT(_index < changes.list.size(),
                  "the frame's list stays as it is while it is told");
    apply(changes.list[_index], changes.at);
}

bool Delivery::presses_ui_key() const {
    const Change &change = changes.list[_index];
    return change.down && !change.wheel && navigates_ui(change.what);
}

void set_layer_input(bool reachable) { reading.layer_input = reachable; }
bool layer_input() { return reading.layer_input; }

void reset() {
    registry.actions.clear();
    frames.now = DeviceState{};
    frames.before = DeviceState{};
    frames.have_previous = false;
    changes.list.clear();
    changes.kept.clear();
    changes.hidden = false;
    hands.gamepad = false;
    counted.clicks = {};
    reading.layer_input = true;
    reading.deadzone = RMP_INPUT_DEADZONE;
    registry.factory_installed = false;
    frames.sample = sample_with_raylib;
}

} // namespace detail

// ---------------------------------------------------------------------------

bool pressed(std::string_view name) { return action_state(name, Edge::HELD); }
bool just_pressed(std::string_view name) { return action_state(name, Edge::DOWN); }
bool just_released(std::string_view name) { return action_state(name, Edge::UP); }

bool pressed(::KeyboardKey key) { return raw_edge(Device::KEY, key, Edge::HELD); }
bool pressed(::MouseButton button) { return raw_edge(Device::MOUSE, button, Edge::HELD); }
bool pressed(::GamepadButton button) {
    return raw_edge(Device::PAD_BUTTON, button, Edge::HELD);
}
bool just_pressed(::KeyboardKey key) { return raw_edge(Device::KEY, key, Edge::DOWN); }
bool just_pressed(::MouseButton button) {
    return raw_edge(Device::MOUSE, button, Edge::DOWN);
}
bool just_pressed(::GamepadButton button) {
    return raw_edge(Device::PAD_BUTTON, button, Edge::DOWN);
}
bool just_released(::KeyboardKey key) { return raw_edge(Device::KEY, key, Edge::UP); }
bool just_released(::MouseButton button) {
    return raw_edge(Device::MOUSE, button, Edge::UP);
}
bool just_released(::GamepadButton button) {
    return raw_edge(Device::PAD_BUTTON, button, Edge::UP);
}

std::optional<Binding> just_pressed() {
    for (const Change &change : changes.list) {
        if (change.down && !change.wheel && !consumed(change.what)) return change.what;
    }
    return std::nullopt;
}

bool using_gamepad() { return hands.gamepad; }

float wheel() { return consumed_pointer() ? 0.0f : frames.now.wheel; }

// ---------------------------------------------------------------------------
// Event: the same questions, about one change
// ---------------------------------------------------------------------------

namespace {

// Did `what` going `down` start the action, or end it? The other bindings are
// as they were just before; one that something above took is out, but never
// the one this is about, which was handed out.
bool turns(const std::string_view name, const Binding &what, const bool down,
           const Edge edge) {
    ensure_factory();
    return ask(name, [&](const Action &action) {
        const auto out = [&what](const Binding &binding) {
            return binding != what && consumed(binding);
        };
        const auto held = [&](const DeviceState &state) {
            return std::ranges::any_of(bindings_of(action), [&](const Binding &binding) {
                return !out(binding) && binding_down(binding, state);
            });
        };
        // Held when the frame began and when it ends, with nothing shorter than a
        // frame in it: one binding took over from another, and an action is one
        // boolean. A stick that changes ends is handed out where it goes down, so
        // two that do at once let go of one before the other is there.
        if (!hides_an_edge(bindings_of(action), out) && held(frames.before) &&
            held(frames.now)) {
            return false;
        }
        bool before = false;
        bool after = false;
        for (const Binding &binding : bindings_of(action)) {
            const bool mine = binding == what;
            if (out(binding)) continue;
            const bool was = binding_down(binding, changes.at);
            before = before || was;
            after = after || (mine ? down : was);
        }
        return edge == Edge::DOWN ? after && !before : before && !after;
    });
}

bool is_it(const Binding &what, const Device device, const int code) {
    const Binding asked{ device, static_cast<int16_t>(code), 0 };
    note_read(navigates_ui(asked));
    return what == asked;
}

} // namespace

bool Event::just_pressed(const std::string_view name) const {
    return turns(name, _what, _down, Edge::DOWN);
}
bool Event::just_released(const std::string_view name) const {
    return turns(name, _what, _down, Edge::UP);
}
bool Event::just_pressed(const ::KeyboardKey key) const {
    return is_it(_what, Device::KEY, key) && _down;
}
bool Event::just_pressed(const ::MouseButton button) const {
    return is_it(_what, Device::MOUSE, button) && _down;
}
bool Event::just_pressed(const ::GamepadButton button) const {
    return is_it(_what, Device::PAD_BUTTON, button) && _down;
}
bool Event::just_released(const ::KeyboardKey key) const {
    return is_it(_what, Device::KEY, key) && !_down;
}
bool Event::just_released(const ::MouseButton button) const {
    return is_it(_what, Device::MOUSE, button) && !_down;
}
bool Event::just_released(const ::GamepadButton button) const {
    return is_it(_what, Device::PAD_BUTTON, button) && !_down;
}
std::optional<Binding> Event::just_pressed() const {
    return _down ? std::optional(_what) : std::nullopt;
}

float axis_value(::GamepadAxis which) {
    const int index = static_cast<int>(which);
    note_read(navigates_ui(Binding{ Device::PAD_AXIS, static_cast<int16_t>(index), 0 }));
    if (!in_range(index, DeviceState::AXES)) return 0.0f;
    const float raw = frames.now.axes[index];
    if (std::fabs(raw) < reading.deadzone) return 0.0f;
    const float span = 1.0f - reading.deadzone;
    const float scaled =
        (std::fabs(raw) - reading.deadzone) / (span <= 0.0f ? 1.0f : span);
    return raw < 0.0f ? -scaled : scaled;
}

float axis(std::string_view negative, std::string_view positive) {
    ensure_factory();
    // Both at once is 0, which is what somebody mashing both keys expects, and
    // it falls out of the subtraction rather than needing a rule.
    return action_amount(positive) - action_amount(negative);
}

Vector2 vector(std::string_view left, std::string_view right, std::string_view up,
               std::string_view down) {
    ensure_factory();
    Vector2 result{ action_amount(right) - action_amount(left),
                    action_amount(down) - action_amount(up) };
    // NORMALISED, and this is the line the whole function exists for: without
    // it, holding right and down moves you 1.41 times as fast as holding right,
    // which is the single most common bug in 2D movement code.
    //
    // Only when it is longer than 1, so a stick pushed halfway stays halfway.
    const float length = std::sqrt(result.x * result.x + result.y * result.y);
    if (length > 1.0f) {
        result.x /= length;
        result.y /= length;
    }
    return result;
}

float axis() { return axis("move_left", "move_right"); }
Vector2 vector() { return vector("move_left", "move_right", "move_up", "move_down"); }

Vector2 pointer_screen() { return frames.now.pointer; }

// With no scene there is no camera: a game on RMP_ENTRY_POINT samples input
// and never has a stack, and asking current() there is a report, an abort
// under [dev] strict, and a stand-in camera.
Vector2 pointer() {
    if (rmp::Scene::depth() == 0) return frames.now.pointer;
    return rmp::Scene::current().camera.to_world(frames.now.pointer);
}

Vector2 pointer_delta() {
    // No special case for the first frame: begin_frame() makes frames.before equal
    // frames.now there, so this subtraction is already zero.
    return Vector2{ frames.now.pointer.x - frames.before.pointer.x,
                    frames.now.pointer.y - frames.before.pointer.y };
}

bool pointer_down() { return pressed(MOUSE_BUTTON_LEFT); }
bool pointer_pressed() { return just_pressed(MOUSE_BUTTON_LEFT); }
bool pointer_released() { return just_released(MOUSE_BUTTON_LEFT); }

float deadzone() { return reading.deadzone; }

void set_deadzone(float value) {
    // NaN is no dead zone, and no slider makes one: a mistake in the game,
    // which keeps the one it had. Kept, it was a stick that counted as pushed
    // at any reading and an axis_value() of NaN.
    if (std::isnan(value)) {
        RMP_REPORT_ONCE("INPUT: set_deadzone(NaN); the dead zone stays %g.",
                        static_cast<double>(reading.deadzone));
        return;
    }
    // Clamped rather than rejected: this one is reachable from a settings
    // slider, and a slider that can wedge the sticks off is worse than one
    // whose ends do nothing.
    reading.deadzone = value < 0.0f ? 0.0f : (value > 0.95f ? 0.95f : value);
}

bool consumed_pointer() { return !detail::layer_input() || rmp::ui::wants_pointer(); }
bool consumed_keyboard() { return !detail::layer_input() || rmp::ui::wants_keyboard(); }

} // namespace rmp::input
