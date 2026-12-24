// ---------------------------------------------------------------------------
// rmp::input, held to what rmp/input.h says of it for any device state a
// driver, a test or a broken gamepad can hand the seam -- NaN, the infinities
// and values far past -1..1 on a stick, a pointer that is not a number -- and
// any dead zone a game can set:
//
//   - vector() is never longer than 1 and never NaN; axis() and axis_value()
//     stay in -1..1, and a stick's two halves read alike;
//   - a bigger dead zone never makes a stick read more;
//   - set_deadzone() keeps a number in 0..0.95, and refuses one that is not a
//     number, saying so once;
//   - an action is a boolean: pressed() is any of its bindings down, and its
//     edges are the edges of that -- against a model of the frames, with up
//     to nine bindings of every kind (the ninth ignored and said once), and a
//     layer that cannot reach the input hearing none of it;
//   - reading by device is the device state, edges included, and never routed;
//   - the pointer is a finite number of pixels, its delta the difference, and
//     through a scene's camera in world units;
//   - an action nobody defined reads false and 0, and is said once per name;
//   - what _input() is told of a frame, one change at a time, is what
//     just_pressed() and just_released() say of it -- taps shorter than the
//     frame included -- and takes the devices from one frame to the next;
//   - each of those is heard once by every object that listens and then by the
//     scene, front to back, until somebody consumes it.
//
// A counterexample one of these finds becomes a named case in
// tests/input_test.cpp; the commit that added them says what each was seen
// red on.
//
// covers: rmp::Object::_input(const input::Event &)
// covers: rmp::Scene::_input(const input::Event &)
// covers: rmp::input::Event::consume() const
// covers: rmp::input::Event::just_pressed() const
// covers: rmp::input::Event::just_pressed(::GamepadButton) const
// covers: rmp::input::Event::just_pressed(::KeyboardKey) const
// covers: rmp::input::Event::just_pressed(::MouseButton) const
// covers: rmp::input::Event::just_pressed(std::string_view) const
// covers: rmp::input::Event::just_released(::GamepadButton) const
// covers: rmp::input::Event::just_released(::KeyboardKey) const
// covers: rmp::input::Event::just_released(::MouseButton) const
// covers: rmp::input::Event::just_released(std::string_view) const
// covers: rmp::input::Event::wheel() const
// covers: rmp::input::action [template]
// covers: rmp::input::axis()
// covers: rmp::input::axis(std::string_view, std::string_view)
// covers: rmp::input::axis_value(::GamepadAxis)
// covers: rmp::input::consumed_keyboard()
// covers: rmp::input::consumed_pointer()
// covers: rmp::input::deadzone()
// covers: rmp::input::just_pressed()
// covers: rmp::input::just_pressed(::GamepadButton)
// covers: rmp::input::just_pressed(::KeyboardKey)
// covers: rmp::input::just_pressed(::MouseButton)
// covers: rmp::input::just_pressed(std::string_view)
// covers: rmp::input::just_released(::GamepadButton)
// covers: rmp::input::just_released(::KeyboardKey)
// covers: rmp::input::just_released(::MouseButton)
// covers: rmp::input::just_released(std::string_view)
// covers: rmp::input::pointer()
// covers: rmp::input::pointer_delta()
// covers: rmp::input::pointer_down()
// covers: rmp::input::pointer_pressed()
// covers: rmp::input::pointer_released()
// covers: rmp::input::pointer_screen()
// covers: rmp::input::pressed(::GamepadButton)
// covers: rmp::input::pressed(::KeyboardKey)
// covers: rmp::input::pressed(::MouseButton)
// covers: rmp::input::pressed(std::string_view)
// covers: rmp::input::set_deadzone(float)
// covers: rmp::input::stick(::GamepadAxis, int)
// covers: rmp::input::using_gamepad()
// covers: rmp::input::vector()
// covers: rmp::input::vector(std::string_view, std::string_view, std::string_view, std::string_view)
// covers: rmp::input::wheel()
// ---------------------------------------------------------------------------

#include "check.h"
#include "gen.h"

#include "../../src/rmp/input/input_internal.h"
#include "../../src/rmp/internal.h"
#include "../../src/rmp/scene/scene_internal.h"

#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <doctest.h>
#include <rapidcheck.h>
#include <raylib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using rmp::input::detail::Binding;
using rmp::input::detail::Device;
using rmp::input::detail::DeviceState;

// What the fake device hands the seam. The dot says "file state".
struct {
    DeviceState devices;
} fake;

void fake_sample(DeviceState &out) { out = fake.devices; }

// No actions, no history, the fake device and the log off for a property;
// raylib's provider and the log back afterwards.
struct Devices {
    Devices() {
        SetTraceLogLevel(LOG_NONE);
        rmp::input::detail::reset();
        fake.devices = DeviceState{};
        rmp::input::detail::set_sample_provider(fake_sample);
        rmp::detail::reset_reports_for_tests();
    }
    ~Devices() {
        rmp::input::detail::reset();
        fake.devices = DeviceState{};
        rmp::detail::reset_reports_for_tests();
        SetTraceLogLevel(LOG_INFO);
    }
    Devices(const Devices &) = delete;
    Devices &operator=(const Devices &) = delete;
    Devices(Devices &&) = delete;
    Devices &operator=(Devices &&) = delete;
};

// The largest a pointer coordinate reads: past it a float stops counting
// every pixel, and no window is anywhere near (src/rmp/input/input.cpp).
constexpr float POINTER_LIMIT = 16777216.0f;

// A stick's reading: the ones a dead zone is about -- at rest, its ends, a
// hair either side of the default dead zone -- the ones a broken driver sends,
// and any float. By category: inRange would shrink with the run's size.
rc::Gen<float> stick_reading() {
    return rc::gen::weightedOneOf<float>({
        { 2,
          rc::gen::element(0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 0.2f, -0.2f,
                           std::nextafter(0.2f, 1.0f), std::nextafter(0.2f, 0.0f), 0.95f,
                           -0.95f, 0.99f) },
        { 1, rc::gen::element(4.0f, -4.0f, 1.0001f, -1.0001f, 1e30f, -1e30f) },
        { 2, rmp::test::gen::hostile_float() },
    });
}

// A dead zone a game can set: inside 0..0.95, at its ends, past them, and any
// float.
rc::Gen<float> dead_zone() {
    return rc::gen::weightedOneOf<float>({
        { 2, rc::gen::element(0.0f, 0.1f, 0.2f, 0.5f, 0.9f, 0.95f) },
        { 1, rc::gen::element(-1.0f, 0.96f, 1.0f, 2.0f) },
        { 1, rmp::test::gen::hostile_float() },
    });
}

// What a stick's reading is to the framework: a number in -1..1, NaN at rest
// (input.h: "-1..+1").
float as_read(const float raw) {
    if (std::isnan(raw)) return 0.0f;
    return std::fmax(-1.0f, std::fmin(1.0f, raw));
}

// A whole frame of devices: a few keys, buttons and pad buttons down -- codes
// within each enum's range, some past the end of the table -- six stick
// readings, and a pointer.
DeviceState draw_devices() {
    DeviceState state;
    for (const int key :
         *rc::gen::container<std::vector<int>>(rc::gen::weightedOneOf<int>(
             { { 3,
                 rc::gen::element<int>(KEY_A, KEY_D, KEY_W, KEY_S, KEY_SPACE, KEY_ENTER,
                                       KEY_LEFT, KEY_ESCAPE) },
               { 1, rc::gen::inRange(0, DeviceState::KEYS) } }))) {
        state.keys[static_cast<std::size_t>(key)] = true;
    }
    for (const int button : *rc::gen::container<std::vector<int>>(
             rc::gen::inRange(0, DeviceState::MOUSE_BUTTONS))) {
        state.mouse[static_cast<std::size_t>(button)] = true;
    }
    for (const int button : *rc::gen::container<std::vector<int>>(
             rc::gen::inRange(0, DeviceState::PAD_BUTTONS))) {
        state.pad[static_cast<std::size_t>(button)] = true;
    }
    for (float &axis : state.axes) axis = *stick_reading();
    state.pointer =
        Vector2{ *rmp::test::gen::hostile_float(), *rmp::test::gen::hostile_float() };
    return state;
}

// One binding of any kind, its code inside the enum the overloads take: a
// KeyboardKey is 0..511, a MouseButton 0..7, a GamepadButton 0..31, a
// GamepadAxis 0..7 -- casting past those is undefined behaviour by itself --
// and past the end of DeviceState's tables for the last three.
Binding draw_binding() {
    switch (*rc::gen::element(0, 1, 2, 3)) {
        case 0:
            return rmp::input::detail::to_binding(
                static_cast<KeyboardKey>(*rc::gen::weightedOneOf<int>(
                    { { 3, rc::gen::element<int>(KEY_A, KEY_D, KEY_SPACE, KEY_ENTER) },
                      { 1, rc::gen::inRange(0, 512) } })));
        case 1:
            return rmp::input::detail::to_binding(
                static_cast<MouseButton>(*rc::gen::inRange(0, 8)));
        case 2:
            return rmp::input::detail::to_binding(
                static_cast<GamepadButton>(*rc::gen::inRange(0, 32)));
        default:
            return rmp::input::stick(static_cast<GamepadAxis>(*rc::gen::inRange(0, 8)),
                                     *rc::gen::element(-1, 1));
    }
}

// Is `b` down in `state`, read the way input.h says a binding is read?
bool model_down(const Binding &b, const DeviceState &state, const float zone) {
    const auto at = [](const auto &table, int code) {
        return code >= 0 && static_cast<std::size_t>(code) < table.size() &&
            table[static_cast<std::size_t>(code)];
    };
    switch (b.device) {
        case Device::KEY:
            return at(state.keys, b.code);
        case Device::MOUSE:
            return at(state.mouse, b.code);
        case Device::PAD_BUTTON:
            return at(state.pad, b.code);
        case Device::PAD_AXIS: {
            if (b.code < 0 || b.code >= DeviceState::AXES) return false;
            const float v = as_read(state.axes[static_cast<std::size_t>(b.code)]);
            if (std::fabs(v) < zone) return false;
            return b.sign < 0 ? v < 0 : v > 0;
        }
    }
    return false;
}

// rmp::input::action() with however many bindings were drawn -- it is a
// variadic template, so the count is a case of a switch.
void define(const std::string &name, const std::vector<Binding> &b) {
    switch (b.size()) {
        case 1:
            rmp::input::action(name, b[0]);
            return;
        case 2:
            rmp::input::action(name, b[0], b[1]);
            return;
        case 3:
            rmp::input::action(name, b[0], b[1], b[2]);
            return;
        case 4:
            rmp::input::action(name, b[0], b[1], b[2], b[3]);
            return;
        case 5:
            rmp::input::action(name, b[0], b[1], b[2], b[3], b[4]);
            return;
        case 6:
            rmp::input::action(name, b[0], b[1], b[2], b[3], b[4], b[5]);
            return;
        case 7:
            rmp::input::action(name, b[0], b[1], b[2], b[3], b[4], b[5], b[6]);
            return;
        case 8:
            rmp::input::action(name, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
            return;
        default:
            rmp::input::action(name, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                               b[8]);
            return;
    }
}

// A scene on the stack for a property, and none once it ends however it ends.
struct OneScene {
    OneScene() { rmp::scenes::detail::start(std::make_unique<rmp::Scene>()); }
    ~OneScene() { rmp::scenes::detail::shutdown(); }
    OneScene(const OneScene &) = delete;
    OneScene &operator=(const OneScene &) = delete;
    OneScene(OneScene &&) = delete;
    OneScene &operator=(OneScene &&) = delete;
};

// What raylib counted between two frames, on top of what is down now: keys that
// went down, clicks, a turn of the wheel, and what is no key at all.
void draw_between_frames(DeviceState &state) {
    state.queued = *rc::gen::weightedElement<int>(
        { { 3, 0 }, { 3, 1 }, { 2, 3 }, { 1, 16 }, { 1, 99 }, { 1, -5 } });
    for (std::int16_t &key : state.queue)
        key = static_cast<std::int16_t>(*rc::gen::weightedElement<int>({ { 4, KEY_SPACE },
                                                                         { 4, KEY_A },
                                                                         { 2, KEY_W },
                                                                         { 1, 0 },
                                                                         { 1, -1 },
                                                                         { 1, 511 },
                                                                         { 1, 512 } }));
    for (std::uint8_t &clicks : state.clicks)
        clicks = static_cast<std::uint8_t>(
            *rc::gen::weightedElement<int>({ { 6, 0 }, { 2, 1 }, { 1, 2 } }));
    state.wheel = *rc::gen::weightedOneOf<float>(
        { { 3, rc::gen::just(0.0f) }, { 1, rmp::test::gen::hostile_float() } });
}

// A binding whose edges an event tells. The far half of a trigger is the one
// that is not: at rest it reads -1, and that is nothing happening.
Binding draw_told_binding() {
    const Binding b = draw_binding();
    const bool trigger = b.device == Device::PAD_AXIS &&
        (b.code == GAMEPAD_AXIS_LEFT_TRIGGER || b.code == GAMEPAD_AXIS_RIGHT_TRIGGER);
    return trigger && b.sign < 0 ? rmp::input::detail::to_binding(KEY_A) : b;
}

// Who heard what: the objects by the order they were spawned in, the scene as
// -1. `consumer` keeps what it hears. The dot says "file state".
struct {
    std::vector<int> heard;
    int consumer = -2;
} hall;

void hear(const int who, const rmp::input::Event &event) {
    hall.heard.push_back(who);
    if (who == hall.consumer) event.consume();
}

class Listener : public rmp::Object {
public:
    int who = 0;
    void _input(const rmp::input::Event &event) override {
        rmp::Object::_input(event);
        hear(who, event);
    }
};

class Hall : public rmp::Scene {
public:
    void _input(const rmp::input::Event &event) override {
        rmp::Scene::_input(event);
        hear(-1, event);
    }
};

// The edges of one thing, as the events of a frame tell them and as the frame
// does.
struct Edges {
    bool down = false;
    bool up = false;
    bool operator==(const Edges &) const = default;
};

float length(const Vector2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

void frame() { rmp::input::detail::begin_frame(); }

} // namespace

TEST_SUITE("property: input") {
    TEST_CASE("directions stay directions") {
        rmp::test::check(
            "vector() is never longer than 1 and never NaN, for any device state and "
            "dead zone",
            [] {
                const Devices devices;
                rmp::input::set_deadzone(*dead_zone());
                // Four more actions on the sticks, so vector() of names reads
                // two sticks pushing one way.
                rmp::input::action("l", rmp::input::stick(GAMEPAD_AXIS_RIGHT_X, -1),
                                   rmp::input::stick(GAMEPAD_AXIS_LEFT_X, -1));
                rmp::input::action("r", rmp::input::stick(GAMEPAD_AXIS_RIGHT_X, 1),
                                   KEY_D);
                rmp::input::action("u", rmp::input::stick(GAMEPAD_AXIS_RIGHT_Y, -1));
                rmp::input::action("d", rmp::input::stick(GAMEPAD_AXIS_LEFT_TRIGGER, 1));
                const int frames = *rc::gen::inRange(1, 4);
                for (int f = 0; f < frames; ++f) {
                    fake.devices = draw_devices();
                    frame();
                    for (const Vector2 v : { rmp::input::vector(),
                                             rmp::input::vector("l", "r", "u", "d") }) {
                        RC_ASSERT(std::isfinite(v.x));
                        RC_ASSERT(std::isfinite(v.y));
                        RC_ASSERT(length(v) <= 1.0f + 1e-6f);
                    }
                }
            });

        rmp::test::check(
            "axis() and axis_value() stay in -1..1, and a stick's two halves read alike",
            [] {
                const Devices devices;
                rmp::input::set_deadzone(*dead_zone());
                rmp::input::action("l", rmp::input::stick(GAMEPAD_AXIS_RIGHT_X, -1));
                rmp::input::action("r", rmp::input::stick(GAMEPAD_AXIS_LEFT_Y, 1));
                fake.devices = draw_devices();
                frame();
                for (const float a : { rmp::input::axis(), rmp::input::axis("l", "r") }) {
                    RC_ASSERT(std::isfinite(a));
                    RC_ASSERT(std::fabs(a) <= 1.0f);
                }
                const auto which = static_cast<GamepadAxis>(*rc::gen::inRange(0, 6));
                const float raw = *stick_reading();
                fake.devices.axes[static_cast<std::size_t>(which)] = raw;
                frame();
                const float there = rmp::input::axis_value(which);
                RC_ASSERT(std::isfinite(there));
                RC_ASSERT(std::fabs(there) <= 1.0f);
                if (std::fabs(as_read(raw)) < rmp::input::deadzone())
                    RC_ASSERT(there == 0.0f);
                fake.devices.axes[static_cast<std::size_t>(which)] = -raw;
                frame();
                RC_ASSERT(rmp::input::axis_value(which) == -there);
            });

        rmp::test::check("a bigger dead zone never makes a stick read more", [] {
            const Devices devices;
            const float raw = *stick_reading();
            const float a = *dead_zone();
            const float b = *dead_zone();
            fake.devices.axes[GAMEPAD_AXIS_LEFT_X] = raw;
            frame();
            rmp::input::set_deadzone(a);
            const float zone_a = rmp::input::deadzone();
            const float value_a = std::fabs(rmp::input::axis_value(GAMEPAD_AXIS_LEFT_X));
            const float amount_a = std::fabs(rmp::input::axis());
            rmp::input::set_deadzone(b);
            const float zone_b = rmp::input::deadzone();
            const float value_b = std::fabs(rmp::input::axis_value(GAMEPAD_AXIS_LEFT_X));
            const float amount_b = std::fabs(rmp::input::axis());
            RC_PRE(zone_a != zone_b);
            // A millionth for the rounding of two divisions.
            const bool a_smaller = zone_a < zone_b;
            const float more = a_smaller ? value_b : value_a;
            const float less = a_smaller ? value_a : value_b;
            RC_ASSERT(more <= less + 1e-6f);
            RC_ASSERT((a_smaller ? amount_b : amount_a) <=
                      (a_smaller ? amount_a : amount_b) + 1e-6f);
        });

        rmp::test::check("set_deadzone keeps a number in 0..0.95, and one that is not a "
                         "number changes "
                         "nothing and is said once",
                         [] {
                             const Devices devices;
                             const float first = *dead_zone();
                             rmp::input::set_deadzone(first);
                             const float kept = rmp::input::deadzone();
                             RC_ASSERT(kept >= 0.0f);
                             RC_ASSERT(kept <= 0.95f);
                             if (std::isnan(first)) {
                                 RC_ASSERT(kept == RMP_INPUT_DEADZONE);
                             } else if (first >= 0 && first <= 0.95f) {
                                 RC_ASSERT(kept == first);
                             }
                             const int before = rmp::detail::report_count();
                             for (int again = 0; again < 2; ++again) {
                                 rmp::input::set_deadzone(
                                     std::numeric_limits<float>::quiet_NaN());
                                 RC_ASSERT(rmp::input::deadzone() == kept);
                             }
                             RC_ASSERT(rmp::detail::report_count() ==
                                       (std::isnan(first) ? before : before + 1));
                         });
    }

    TEST_CASE("an action is a boolean") {
        rmp::test::check(
            "an action is held while any of its bindings is down, and its edges are the "
            "edges of that",
            [] {
                const Devices devices;
                const std::size_t count =
                    *rc::gen::element<std::size_t>(1, 2, 3, 4, 8, 9);
                std::vector<Binding> bindings;
                bindings.reserve(count);
                for (std::size_t i = 0; i < count; ++i)
                    bindings.push_back(draw_binding());
                rmp::input::set_deadzone(*rc::gen::element(0.0f, 0.2f, 0.5f));
                const std::string name =
                    *rc::gen::element<std::string>("jump", "", "fire");
                define(name, bindings);
                // The ninth binding is past the table: ignored, and said once.
                RC_ASSERT(rmp::detail::report_count() == (count > 8 ? 1 : 0));
                define(name, bindings);
                RC_ASSERT(rmp::detail::report_count() == (count > 8 ? 1 : 0));
                const std::size_t live = std::min<std::size_t>(count, 8);
                const auto held = [&](const DeviceState &state) {
                    return std::any_of(
                        bindings.begin(),
                        bindings.begin() + static_cast<std::ptrdiff_t>(live),
                        [&](const Binding &b) {
                            return model_down(b, state, rmp::input::deadzone());
                        });
                };
                DeviceState before;
                bool first = true;
                const int frames = *rc::gen::inRange(1, 8);
                for (int f = 0; f < frames; ++f) {
                    // Each frame the last one with a little changed, or another.
                    if (*rc::gen::element(0, 1, 2) == 0 || first) {
                        fake.devices = draw_devices();
                    } else {
                        const Binding &touched =
                            bindings[*rc::gen::inRange<std::size_t>(0, live)];
                        if (touched.device == Device::KEY && touched.code >= 0 &&
                            touched.code < DeviceState::KEYS) {
                            auto &key =
                                fake.devices.keys[static_cast<std::size_t>(touched.code)];
                            key = !key;
                        }
                    }
                    frame();
                    const DeviceState now = fake.devices;
                    if (first) before = now;
                    first = false;
                    // A layer the input cannot reach hears nothing by name.
                    const bool reachable = *rc::gen::element(true, true, true, false);
                    rmp::input::detail::set_layer_input(reachable);
                    const bool was = held(before);
                    const bool is = held(now);
                    RC_ASSERT(rmp::input::pressed(name) == (reachable && is));
                    RC_ASSERT(rmp::input::just_pressed(name) ==
                              (reachable && is && !was));
                    RC_ASSERT(rmp::input::just_released(name) ==
                              (reachable && !is && was));
                    before = now;
                }
            });

        rmp::test::check(
            "an action nobody defined reads false and 0, and is said once per name", [] {
                const Devices devices;
                fake.devices = draw_devices();
                frame();
                // NUL and all: the report is keyed by the whole name, so a
                // name that differs from it only past a NUL is a second
                // mistake, and said -- as C strings the two were one key.
                const std::string name = *rmp::test::gen::hostile_string();
                RC_PRE(name.rfind("move_", 0) != 0 && name.rfind("ui_", 0) != 0);
                for (int again = 0; again < 2; ++again) {
                    RC_ASSERT(!rmp::input::pressed(name));
                    RC_ASSERT(!rmp::input::just_pressed(name));
                    RC_ASSERT(!rmp::input::just_released(name));
                    RC_ASSERT(rmp::input::axis(name, name) == 0.0f);
                    const Vector2 v = rmp::input::vector(name, name, name, name);
                    RC_ASSERT(v.x == 0.0f);
                    RC_ASSERT(v.y == 0.0f);
                }
                RC_ASSERT(rmp::detail::report_count() == 2); // false, and 0
                const std::string past_a_nul = name + std::string("\0x", 2);
                RC_ASSERT(!rmp::input::pressed(past_a_nul));
                RC_ASSERT(rmp::input::axis(past_a_nul, past_a_nul) == 0.0f);
                RC_ASSERT(rmp::detail::report_count() == 4);
            });

        rmp::test::check("stick() is one half of one axis for any sign", [] {
            const auto which = static_cast<GamepadAxis>(*rc::gen::inRange(0, 8));
            const int sign = *rc::gen::arbitrary<int>();
            const Binding b = rmp::input::stick(which, sign);
            RC_ASSERT(b.device == Device::PAD_AXIS);
            RC_ASSERT(b.code == static_cast<int>(which));
            RC_ASSERT(b.sign == (sign < 0 ? -1 : 1));
        });
    }

    TEST_CASE("an event is a difference between two frames") {
        rmp::test::check(
            "what _input() is told is what just_pressed() and just_released() say", [] {
                const Devices devices;
                rmp::input::set_deadzone(*dead_zone());
                const std::vector<std::string> names{ "one", "two", "three" };
                for (const std::string &name : names) {
                    std::vector<Binding> bindings;
                    const auto count = *rc::gen::inRange<std::size_t>(1, 5);
                    bindings.reserve(count);
                    while (bindings.size() < count)
                        bindings.push_back(draw_told_binding());
                    define(name, bindings);
                }
                frame();
                DeviceState last = fake.devices;
                const int frames = *rc::gen::inRange(1, 5);
                for (int f = 0; f < frames; ++f) {
                    fake.devices = draw_devices();
                    // A frame like the one before but for what is between them,
                    // as often as not: the taps a state cannot show.
                    if (*rc::gen::arbitrary<bool>()) fake.devices = last;
                    draw_between_frames(fake.devices);
                    frame();
                    std::vector<Edges> told(names.size());
                    std::array<Edges, DeviceState::KEYS> keys{};
                    std::array<Edges, 7> buttons{};
                    std::array<Edges, DeviceState::PAD_BUTTONS> pad{};
                    std::array<int, DeviceState::KEYS> presses{};
                    DeviceState reached = last;
                    std::optional<Binding> first;
                    float wheel = 0;
                    for (std::size_t i = 0; i < rmp::input::detail::Delivery::count();
                         ++i) {
                        const rmp::input::detail::Delivery turn(i);
                        const rmp::input::Event &event = turn.event();
                        RC_ASSERT(!turn.kept());
                        RC_ASSERT(!turn.consumed());
                        for (std::size_t n = 0; n < names.size(); ++n) {
                            told[n].down = told[n].down || event.just_pressed(names[n]);
                            told[n].up = told[n].up || event.just_released(names[n]);
                        }
                        int changed = event.wheel() != 0 ? 1 : 0;
                        const auto what = event.just_pressed();
                        const auto tell = [&](const auto which, auto &edges, auto &state,
                                              const Device device) {
                            for (std::size_t c = 0; c < edges.size(); ++c) {
                                // Of five hundred keys, the ones it can be.
                                const bool said = what && what->device == device &&
                                    std::cmp_equal(what->code, c);
                                if (!said && !state[c]) continue;
                                // Any number the enum has room for is one of its values.
                                // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
                                const auto code = static_cast<decltype(which)>(c);
                                const bool down = event.just_pressed(code);
                                const bool up = event.just_released(code);
                                RC_ASSERT(down == said);
                                RC_ASSERT(!(down && up));
                                if (!down && !up) continue;
                                ++changed;
                                // Never a press of what is down.
                                RC_ASSERT(state[c] == up);
                                state[c] = down;
                                edges[c].down = edges[c].down || down;
                                edges[c].up = edges[c].up || up;
                            }
                        };
                        tell(KEY_NULL, keys, reached.keys, Device::KEY);
                        tell(MOUSE_BUTTON_LEFT, buttons, reached.mouse, Device::MOUSE);
                        tell(GAMEPAD_BUTTON_UNKNOWN, pad, reached.pad,
                             Device::PAD_BUTTON);
                        RC_ASSERT(changed <= 1);
                        if (what && !first) first = what;
                        if (what && what->device == Device::KEY)
                            ++presses[static_cast<std::size_t>(what->code)];
                        wheel += event.wheel();
                        if (*rc::gen::arbitrary<bool>()) {
                            event.consume();
                            RC_ASSERT(turn.consumed());
                        }
                    }
                    for (std::size_t n = 0; n < names.size(); ++n) {
                        RC_ASSERT(told[n] ==
                                  (Edges{ rmp::input::just_pressed(names[n]),
                                          rmp::input::just_released(names[n]) }));
                    }
                    const auto agrees = [](const auto which, const auto &edges) {
                        for (std::size_t c = 0; c < edges.size(); ++c) {
                            // Any number the enum has room for is one of its values.
                            // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
                            const auto code = static_cast<decltype(which)>(c);
                            RC_ASSERT(edges[c] ==
                                      (Edges{ rmp::input::just_pressed(code),
                                              rmp::input::just_released(code) }));
                        }
                    };
                    agrees(KEY_NULL, keys);
                    agrees(MOUSE_BUTTON_LEFT, buttons);
                    agrees(GAMEPAD_BUTTON_UNKNOWN, pad);
                    // One after another, they are the whole way from one frame
                    // to the next; and every press raylib queued is in it.
                    RC_ASSERT(reached.keys == fake.devices.keys);
                    RC_ASSERT(reached.pad == fake.devices.pad);
                    const int queued =
                        std::clamp(fake.devices.queued, 0, DeviceState::QUEUE);
                    std::array<int, DeviceState::KEYS> counted{};
                    for (int i = 0; i < queued; ++i) {
                        const int key = fake.devices.queue[static_cast<std::size_t>(i)];
                        if (key > 0 && key < DeviceState::KEYS)
                            ++counted[static_cast<std::size_t>(key)];
                    }
                    for (std::size_t k = 0; k < counted.size(); ++k)
                        RC_ASSERT(presses[k] >= counted[k]);
                    RC_ASSERT(first == rmp::input::just_pressed());
                    RC_ASSERT(wheel == rmp::input::wheel());
                    RC_ASSERT(std::isfinite(wheel));
                    last = fake.devices;
                    last.queued = 0;
                    last.clicks = {};
                    last.wheel = 0;
                }
            });

        rmp::test::check(
            "a tap of what an action is not bound to is nothing to that action", [] {
                // The same frames twice, one time with taps of three things no action
                // has in them, and every answer the same.
                const Devices devices;
                const float zone = *dead_zone();
                std::vector<Binding> bindings;
                const auto count = *rc::gen::inRange<std::size_t>(1, 5);
                while (bindings.size() < count) {
                    const Binding b = draw_told_binding();
                    const bool tapped = b.device == Device::MOUSE ||
                        (b.device == Device::KEY &&
                         (b.code == KEY_KP_7 || b.code == KEY_KP_8));
                    if (!tapped) bindings.push_back(b);
                }
                struct Played {
                    DeviceState state;
                    std::array<bool, 3> taps{};
                };
                std::vector<Played> frames;
                const int length = *rc::gen::inRange(1, 6);
                for (int f = 0; f < length; ++f) {
                    Played played{ .state = draw_devices() };
                    // Taps, and not presses that go on.
                    played.state.keys[KEY_KP_7] = false;
                    played.state.keys[KEY_KP_8] = false;
                    played.state.mouse = {};
                    if (*rc::gen::arbitrary<bool>()) draw_between_frames(played.state);
                    played.state.clicks = {};
                    for (bool &tap : played.taps) tap = *rc::gen::arbitrary<bool>();
                    frames.push_back(played);
                }
                struct Said {
                    Edges asked;
                    Edges told;
                    bool held = false;
                    bool operator==(const Said &) const = default;
                };
                const auto play = [&](const bool with_taps) {
                    const Devices fresh;
                    rmp::input::set_deadzone(zone);
                    define("one", bindings);
                    frame();
                    std::vector<Said> said;
                    for (const Played &played : frames) {
                        fake.devices = played.state;
                        DeviceState &now = fake.devices;
                        const auto tap = [](const int key) {
                            DeviceState &state = fake.devices;
                            state.queued =
                                std::clamp(state.queued, 0, DeviceState::QUEUE - 1);
                            state.queue[static_cast<std::size_t>(state.queued++)] =
                                static_cast<std::int16_t>(key);
                        };
                        // Room for them either way: the queue is only so long.
                        now.queued = std::min(now.queued, DeviceState::QUEUE - 2);
                        if (with_taps && played.taps[0]) tap(KEY_KP_7);
                        if (with_taps && played.taps[1]) tap(KEY_KP_8);
                        if (with_taps && played.taps[2])
                            now.clicks[MOUSE_BUTTON_LEFT] = 1;
                        frame();
                        Said one{ .asked = { rmp::input::just_pressed("one"),
                                             rmp::input::just_released("one") },
                                  .held = rmp::input::pressed("one") };
                        for (std::size_t i = 0; i < rmp::input::detail::Delivery::count();
                             ++i) {
                            const rmp::input::detail::Delivery turn(i);
                            one.told.down =
                                one.told.down || turn.event().just_pressed("one");
                            one.told.up =
                                one.told.up || turn.event().just_released("one");
                        }
                        said.push_back(one);
                    }
                    return said;
                };
                RC_ASSERT(play(false) == play(true));
            });

        rmp::test::check(
            "a press is heard front to back, once each, until somebody consumes it", [] {
                const Devices devices;
                rmp::scenes::detail::start(std::make_unique<Hall>());
                const std::vector<int> layers =
                    *rc::gen::container<std::vector<int>>(rc::gen::inRange(-2, 3));
                std::vector<int> order;
                for (std::size_t i = 0; i < layers.size(); ++i) {
                    if (*rc::gen::arbitrary<bool>()) rmp::Scene::current().spawn();
                    rmp::Scene::current().spawn<Listener>({ .layer = layers[i] }).who =
                        static_cast<int>(i);
                    order.insert(order.begin(), static_cast<int>(i));
                }
                std::ranges::stable_sort(order, [&layers](const int a, const int b) {
                    return layers[static_cast<std::size_t>(a)] >
                        layers[static_cast<std::size_t>(b)];
                });
                order.push_back(-1);
                frame();
                for (int f = 0; f < 3; ++f) {
                    fake.devices = draw_devices();
                    draw_between_frames(fake.devices);
                    hall.heard.clear();
                    hall.consumer =
                        *rc::gen::inRange(-2, static_cast<int>(layers.size()));
                    frame();
                    std::vector<int> expected;
                    for (std::size_t n = 0; n < rmp::input::detail::Delivery::count();
                         ++n) {
                        for (const int who : order) {
                            expected.push_back(who);
                            if (who == hall.consumer) break;
                        }
                    }
                    rmp::scenes::detail::update(0.0f);
                    RC_ASSERT(hall.heard == expected);
                }
                rmp::scenes::detail::shutdown();
            });

        rmp::test::check("using_gamepad() is whatever moved last", [] {
            const Devices devices;
            frame();
            bool gamepad = false;
            const std::vector<int> moves =
                *rc::gen::container<std::vector<int>>(rc::gen::element(0, 1, 2, 3, 4, 5));
            for (const int move : moves) {
                fake.devices.wheel = 0;
                switch (move) {
                    case 0:
                        fake.devices.keys[KEY_A] = !fake.devices.keys[KEY_A];
                        break;
                    case 1:
                        fake.devices.mouse[1] = !fake.devices.mouse[1];
                        break;
                    case 2:
                        fake.devices.wheel = 1;
                        break;
                    case 3:
                        fake.devices.pad[7] = !fake.devices.pad[7];
                        break;
                    case 4:
                        fake.devices.axes[2] = fake.devices.axes[2] == 0 ? 1.0f : 0.0f;
                        break;
                    default: // nothing
                        break;
                }
                if (move < 5) gamepad = move >= 3;
                frame();
                RC_ASSERT(rmp::input::using_gamepad() == gamepad);
            }
        });
    }

    TEST_CASE("the raw reads are the devices") {
        rmp::test::check(
            "reading by device is the device state, edges included, and never routed",
            [] {
                const Devices devices;
                DeviceState before;
                const int frames = *rc::gen::inRange(1, 6);
                for (int f = 0; f < frames; ++f) {
                    fake.devices = draw_devices();
                    frame();
                    const DeviceState now = fake.devices;
                    if (f == 0) before = now;
                    rmp::input::detail::set_layer_input(*rc::gen::arbitrary<bool>());
                    const auto key = static_cast<std::size_t>(*rc::gen::inRange(0, 512));
                    const auto k = static_cast<KeyboardKey>(key);
                    RC_ASSERT(rmp::input::pressed(k) == now.keys[key]);
                    RC_ASSERT(rmp::input::just_pressed(k) ==
                              (now.keys[key] && !before.keys[key]));
                    RC_ASSERT(rmp::input::just_released(k) ==
                              (!now.keys[key] && before.keys[key]));
                    const auto button = static_cast<std::size_t>(*rc::gen::inRange(0, 8));
                    const auto m = static_cast<MouseButton>(button);
                    RC_ASSERT(rmp::input::pressed(m) == now.mouse[button]);
                    RC_ASSERT(rmp::input::just_pressed(m) ==
                              (now.mouse[button] && !before.mouse[button]));
                    RC_ASSERT(rmp::input::just_released(m) ==
                              (!now.mouse[button] && before.mouse[button]));
                    const auto pad = static_cast<std::size_t>(*rc::gen::inRange(0, 32));
                    const auto p = static_cast<GamepadButton>(pad);
                    const bool down = pad < now.pad.size() && now.pad[pad];
                    const bool was = pad < before.pad.size() && before.pad[pad];
                    RC_ASSERT(rmp::input::pressed(p) == down);
                    RC_ASSERT(rmp::input::just_pressed(p) == (down && !was));
                    RC_ASSERT(rmp::input::just_released(p) == (!down && was));
                    const bool left = now.mouse[MOUSE_BUTTON_LEFT];
                    const bool left_was = before.mouse[MOUSE_BUTTON_LEFT];
                    RC_ASSERT(rmp::input::pointer_down() == left);
                    RC_ASSERT(rmp::input::pointer_pressed() == (left && !left_was));
                    RC_ASSERT(rmp::input::pointer_released() == (!left && left_was));
                    // What is consumed is the layer's, or the interface's.
                    const bool layer = rmp::input::detail::layer_input();
                    RC_ASSERT(rmp::input::consumed_pointer() ==
                              (!layer || rmp::ui::wants_pointer()));
                    RC_ASSERT(rmp::input::consumed_keyboard() ==
                              (!layer || rmp::ui::wants_keyboard()));
                    before = now;
                }
            });

        rmp::test::check(
            "the pointer is a finite number of pixels, its delta the difference, and in "
            "world units through the scene's camera",
            [] {
                const Devices devices;
                Vector2 last{ 0, 0 };
                const bool scene = *rc::gen::arbitrary<bool>();
                const std::unique_ptr<OneScene> stack =
                    scene ? std::make_unique<OneScene>() : nullptr;
                const int frames = *rc::gen::inRange(1, 6);
                for (int f = 0; f < frames; ++f) {
                    fake.devices = draw_devices();
                    frame();
                    const Vector2 raw = fake.devices.pointer;
                    // A coordinate that is not a number is the last one; one
                    // past POINTER_LIMIT is held there.
                    const auto read = [](float v, float was) {
                        return std::isnan(v)
                            ? was
                            : std::fmax(-POINTER_LIMIT, std::fmin(POINTER_LIMIT, v));
                    };
                    const Vector2 want{ read(raw.x, last.x), read(raw.y, last.y) };
                    const Vector2 got = rmp::input::pointer_screen();
                    RC_ASSERT(got.x == want.x);
                    RC_ASSERT(got.y == want.y);
                    const Vector2 delta = rmp::input::pointer_delta();
                    RC_ASSERT(std::isfinite(delta.x));
                    RC_ASSERT(std::isfinite(delta.y));
                    RC_ASSERT(delta.x == (f == 0 ? 0.0f : want.x - last.x));
                    RC_ASSERT(delta.y == (f == 0 ? 0.0f : want.y - last.y));
                    const Vector2 world = rmp::input::pointer();
                    if (scene) {
                        const Vector2 through =
                            rmp::Scene::current().camera.to_world(got);
                        RC_ASSERT(world.x == through.x);
                        RC_ASSERT(world.y == through.y);
                    } else {
                        RC_ASSERT(world.x == got.x);
                        RC_ASSERT(world.y == got.y);
                    }
                    last = want;
                }
            });
    }
}
