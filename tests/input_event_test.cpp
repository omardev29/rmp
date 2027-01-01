// ===========================================================================
// _input(): what a scene and an object are told, by whom, and in what order
// (include/rmp/input.h, "Being told"), and what goes with it -- a tap shorter
// than a frame, the wheel, what was just pressed, whose hands are where.
//
// The devices come from a DeviceState written by hand, as in input_test.cpp;
// the scenes and the interface are the real ones, with no window.
// ===========================================================================

#include <doctest.h>

#include "../src/rmp/input/input_internal.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/ui/internal.h"

#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using rmp::input::Binding;
using rmp::input::Device;
using rmp::input::Event;
using rmp::input::detail::DeviceState;

// What the player does, as rmp::input and rmp::ui each read it, and what was
// heard of it, in order. The dot says "file state".
struct {
    DeviceState devices;
    Clay_Vector2 pointer{ -1, -1 };
    bool down = false;
} feed;

struct {
    std::string log;
    std::string consumer; // the one that keeps what it hears
    std::function<void(const Event &)> scene; // more for the scene under test to do
    std::function<void()> update;
    std::string field; // of the interface's text field
} test;

void devices_feed(DeviceState &out) {
    out = feed.devices;
    // Of one sample, as raylib's are.
    feed.devices.wheel = 0;
    feed.devices.queued = 0;
    feed.devices.clicks = {};
}
void pointer_feed(Clay_Vector2 &position, bool &down) {
    position = feed.pointer;
    down = feed.down;
}
void no_nav(rmp::ui::detail::NavState &out) { out = {}; }

// NOLINTBEGIN(custom-rmp-raw-pointer): Clay's signature, not ours to choose
Clay_Dimensions measure_stub(Clay_StringSlice text, Clay_TextElementConfig *config,
                             void * /*user*/) {
    // NOLINTEND(custom-rmp-raw-pointer)
    const float size = config != nullptr ? static_cast<float>(config->fontSize) : 16.0f;
    return Clay_Dimensions{ static_cast<float>(text.length) * size * 0.5f, size };
}

void hold(const ::KeyboardKey key, const bool down = true) {
    feed.devices.keys[key] = down;
}
void hold(const ::MouseButton button, const bool down = true) {
    feed.devices.mouse[button] = down;
}
void hold(const ::GamepadButton button, const bool down = true) {
    feed.devices.pad[button] = down;
}
// As raylib queues it: whether it is still down when the frame looks is hold()'s.
void queue(const ::KeyboardKey key) {
    feed.devices.queue[static_cast<std::size_t>(feed.devices.queued++)] =
        static_cast<std::int16_t>(key);
}

std::string name_of(const Event &event) {
    if (event.wheel() != 0) return event.wheel() > 0 ? "wheel+" : "wheel-";
    if (const auto what = event.just_pressed()) {
        const std::string sign = what->sign < 0 ? "-" : what->sign > 0 ? "+" : "";
        const char kind = "kmba"[static_cast<int>(what->device)];
        return "+" + std::string(1, kind) + std::to_string(what->code) + sign;
    }
    // The keys these tests press, and every button there is.
    for (const ::KeyboardKey key :
         { KEY_SPACE, KEY_A, KEY_B, KEY_F, KEY_J, KEY_K, KEY_M, KEY_P, KEY_W, KEY_Z }) {
        if (event.just_released(key)) return "-k" + std::to_string(key);
    }
    for (int button = 0; button < 7; ++button) {
        if (event.just_released(static_cast<::MouseButton>(button)))
            return "-m" + std::to_string(button);
    }
    for (int button = 0; button < DeviceState::PAD_BUTTONS; ++button) {
        if (event.just_released(static_cast<::GamepadButton>(button)))
            return "-b" + std::to_string(button);
    }
    return "-a";
}

void heard(const std::string_view who, const Event &event) {
    if (!test.log.empty()) test.log += ' ';
    test.log += who;
    test.log += name_of(event);
    if (test.consumer == who) event.consume();
}

std::string take_log() { return std::exchange(test.log, std::string{}); }

template <char Name> class Ear : public rmp::Object {
public:
    void _input(const Event &event) override {
        heard(std::string(1, Name), event);
        rmp::Object::_input(event); // empty, and there to be called
    }
};

class Stage : public rmp::Scene {
public:
    void _input(const Event &event) override {
        heard("s", event);
        rmp::Scene::_input(event);
        if (test.scene) test.scene(event);
    }
    void _update(float /*delta*/) override {
        if (test.update) test.update();
    }
};

// On top of the stage: what it lets through is the test's.
class Above : public rmp::Scene {
public:
    void _input(const Event &event) override { heard("t", event); }
};

// An interface with a button in its middle and a text field.
class Panel : public Stage {
public:
    void _draw() override {
        rmp::ui::begin();
        rmp::ui::button("Play");
        rmp::ui::text_input("Name", test.field);
        rmp::ui::end();
    }
};

void run_frame() {
    rmp::input::detail::begin_frame();
    rmp::ui::detail::begin_frame();
    rmp::scenes::detail::update(1.0f / 60.0f);
    rmp::scenes::detail::draw();
    rmp::ui::detail::end_frame();
    rmp::scenes::detail::apply_pending();
    rmp::objects::detail::collect();
}

struct Fixture {
    Fixture() {
        clean();
        rmp::input::detail::set_sample_provider(devices_feed);
        rmp::ui::detail::set_measure_provider(measure_stub);
        rmp::ui::detail::set_pointer_provider(pointer_feed);
        rmp::ui::detail::set_nav_provider(no_nav);
        rmp::ui::detail::set_test_viewport(1280, 720);
        rmp::input::action("jump", KEY_SPACE, KEY_W, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        rmp::input::action("fire", MOUSE_BUTTON_LEFT, KEY_F);
        rmp::input::action("left", rmp::input::stick(GAMEPAD_AXIS_LEFT_X, -1));
        rmp::input::action("right", rmp::input::stick(GAMEPAD_AXIS_LEFT_X, 1));
    }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
    ~Fixture() {
        clean();
        rmp::ui::detail::set_measure_provider(rmp::ui::detail::measure_with_raylib);
        rmp::ui::detail::set_pointer_provider(rmp::ui::detail::pointer_from_raylib);
        rmp::ui::detail::set_nav_provider(rmp::ui::detail::nav_from_raylib);
        rmp::ui::detail::set_test_viewport(0, 0);
    }

    static void clean() {
        rmp::scenes::detail::shutdown();
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_pointer_for_tests();
        rmp::input::detail::reset();
        feed.devices = {};
        feed.pointer = { -1, -1 };
        feed.down = false;
        test.log.clear();
        test.consumer.clear();
        test.scene = nullptr;
        test.update = nullptr;
        test.field.clear();
    }

    // The scene, on its own, one quiet frame old: the first frame has no edges.
    template <class T = Stage> static T &start() {
        rmp::scenes::detail::start(std::make_unique<T>());
        run_frame();
        take_log();
        return static_cast<T &>(rmp::Scene::current());
    }
    template <class T> static T &push() {
        rmp::Scene::push<T>();
        run_frame();
        take_log();
        return static_cast<T &>(rmp::Scene::current());
    }
};

// What _update() read of "jump" and of Space this frame: d down, u up, h held.
std::string polled(const bool down, const bool up, const bool held) {
    return std::string(down ? "d" : "") + (up ? "u" : "") + (held ? "h" : "");
}

} // namespace

TEST_SUITE("input: being told") {
    TEST_CASE("one call for each press and each release, and none when nothing happens") {
        const Fixture fix;
        Fixture::start().spawn<Ear<'a'>>();
        run_frame();
        CHECK(take_log().empty());
        hold(KEY_SPACE);
        run_frame();
        CHECK(take_log() == "a+k32 s+k32");
        run_frame(); // held: nothing happens
        CHECK(take_log().empty());
        hold(KEY_SPACE, false);
        hold(MOUSE_BUTTON_RIGHT);
        run_frame(); // what goes down comes first
        CHECK(take_log() == "a+m1 s+m1 a-k32 s-k32");
        hold(MOUSE_BUTTON_RIGHT, false);
        hold(GAMEPAD_BUTTON_MIDDLE_RIGHT);
        run_frame();
        CHECK(take_log() == "a+b15 s+b15 a-m1 s-m1");
        feed.devices.pointer = { 300, 200 }; // the mouse moving is not an event
        run_frame();
        CHECK(take_log().empty());
    }

    TEST_CASE("what is held when the game starts is not a press") {
        const Fixture fix;
        hold(KEY_SPACE);
        queue(KEY_SPACE);
        feed.devices.clicks[MOUSE_BUTTON_LEFT] = 3;
        feed.devices.wheel = 2;
        rmp::scenes::detail::start(std::make_unique<Stage>());
        run_frame();
        CHECK(take_log().empty());
        CHECK_FALSE(rmp::input::just_pressed().has_value());
        CHECK(rmp::input::wheel() == 0);
    }

    TEST_CASE("an event answers for its own key, by name and by device") {
        const Fixture fix;
        Fixture::start();
        std::vector<std::string> said;
        test.scene = [&said](const Event &event) {
            std::string s;
            if (event.just_pressed("jump")) s += "jump+";
            if (event.just_released("jump")) s += "jump-";
            if (event.just_pressed("fire")) s += "fire+";
            if (event.just_pressed(KEY_SPACE)) s += "space+";
            if (event.just_released(KEY_SPACE)) s += "space-";
            if (event.just_pressed(KEY_W)) s += "w+";
            if (event.just_pressed(MOUSE_BUTTON_LEFT)) s += "left+";
            if (event.just_released(MOUSE_BUTTON_LEFT)) s += "left-";
            if (event.just_pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) s += "a+";
            if (event.just_released(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) s += "a-";
            said.push_back(s);
        };
        using Said = std::vector<std::string>;
        hold(KEY_SPACE);
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "jump+space+" });
        // An action is one boolean: a second key on top starts nothing, and the
        // first let go under it ends nothing.
        hold(KEY_W);
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "w+" });
        hold(KEY_SPACE, false);
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "space-" });
        hold(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        hold(KEY_W, false);
        run_frame(); // changed hands inside a frame: held all along
        CHECK(std::exchange(said, Said{}) == Said{ "a+", "" });
        hold(GAMEPAD_BUTTON_RIGHT_FACE_DOWN, false);
        hold(MOUSE_BUTTON_LEFT);
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "fire+left+", "jump-a-" });
        hold(MOUSE_BUTTON_LEFT, false);
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "left-" });
    }

    TEST_CASE("an action nobody defined is said once, by an event too") {
        const Fixture fix;
        Fixture::start();
        rmp::detail::reset_reports_for_tests();
        test.scene = [](const Event &event) {
            CHECK_FALSE(event.just_pressed("jmup"));
            CHECK_FALSE(event.just_released("jmup"));
        };
        hold(KEY_SPACE);
        run_frame();
        hold(KEY_SPACE, false);
        run_frame();
        CHECK(rmp::detail::report_count() == 1);
        rmp::detail::reset_reports_for_tests();
    }

    TEST_CASE("front to back: the higher layer, then the newer object, then the scene") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        stage.spawn<Ear<'a'>>({ .layer = 1 });
        stage.spawn<Ear<'b'>>();
        stage.spawn(); // does not listen
        auto &c = stage.spawn<Ear<'c'>>();
        stage.spawn<Ear<'d'>>({ .layer = 1 });
        c.visible = false; // hears all the same
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "d+k65 a+k65 c+k65 b+k65 s+k65");
        c.layer = 2;
        hold(KEY_A, false);
        run_frame();
        CHECK(take_log() == "c-k65 d-k65 a-k65 b-k65 s-k65");
        c.destroy();
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "d+k65 a+k65 b+k65 s+k65");
    }

    TEST_CASE("consume() stops it where it is, and only that one") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        stage.spawn<Ear<'a'>>();
        stage.spawn<Ear<'b'>>();
        test.consumer = "b";
        hold(KEY_A);
        queue(KEY_A);
        hold(KEY_B);
        queue(KEY_B);
        run_frame();
        CHECK(take_log() == "b+k65 b+k66");
        test.consumer = "a";
        test.update = [] {
            // It is about _input() alone.
            CHECK(rmp::input::just_released(KEY_A));
        };
        hold(KEY_A, false);
        run_frame();
        CHECK(take_log() == "b-k65 a-k65");
    }

    TEST_CASE("a scene under another hears what it is let hear, and only if it runs") {
        const Fixture fix;
        Fixture::start().spawn<Ear<'a'>>();
        auto &above = Fixture::push<Above>();
        above.spawn<Ear<'b'>>();
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "b+k65 t+k65"); // the defaults are a pause menu
        above.input_below = true; // it hears, and does not run: nothing
        hold(KEY_A, false);
        run_frame();
        CHECK(take_log() == "b-k65 t-k65");
        above.updates_below = true;
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "b+k65 t+k65 a+k65 s+k65");
        test.consumer = "t";
        hold(KEY_A, false);
        run_frame();
        CHECK(take_log() == "b-k65 t-k65");
        test.consumer.clear();
        above.input_below = false; // it runs, and does not hear
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "b+k65 t+k65");
    }

    TEST_CASE("a scene pushed from _input() hears from the next frame") {
        const Fixture fix;
        Fixture::start();
        test.scene = [](const Event &event) {
            if (event.just_pressed(KEY_P)) rmp::Scene::push<Above>();
        };
        hold(KEY_P);
        run_frame();
        CHECK(take_log() == "s+k80");
        hold(KEY_P, false);
        run_frame();
        CHECK(take_log() == "t-k80");
        rmp::Scene::pop();
        run_frame();
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "s+k65");
    }

    TEST_CASE("an object may spawn, and destroy, from inside") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        class Splits : public rmp::Object {
        public:
            void _input(const Event &event) override {
                heard("x", event);
                scene().spawn<Ear<'n'>>();
                for (int i = 0; i < 40; ++i) scene().spawn();
                victim->destroy();
                destroy();
            }
            rmp::Handle<rmp::Object> victim;
        };
        const auto &a = stage.spawn<Ear<'a'>>();
        stage.spawn<Splits>().victim = a.handle();
        hold(KEY_A);
        hold(KEY_B);
        run_frame();
        // The new one hears the second; the two that are gone hear nothing.
        CHECK(take_log() == "x+k65 s+k65 n+k66 s+k66");
        hold(KEY_B, false);
        run_frame();
        CHECK(take_log() == "n-k66 s-k66");
    }

    TEST_CASE("what _input() decides, this frame's _update() already sees") {
        const Fixture fix;
        Fixture::start();
        bool jumping = false;
        bool seen = false;
        test.scene = [&jumping](const Event &event) {
            if (event.just_pressed("jump")) jumping = true;
        };
        test.update = [&] { seen = jumping && rmp::input::just_pressed("jump"); };
        hold(KEY_SPACE);
        run_frame();
        CHECK(seen);
    }

    TEST_CASE("one scene's events are not another run's") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        stage.spawn<Ear<'a'>>();
        rmp::Scene::replace<Above>();
        run_frame();
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "t+k65"); // the object went with its scene
    }
}

namespace {
// Types spawn<T>() has to tell apart when it compiles: rmp::detail::HEARS_INPUT.
class Deaf : public rmp::Object {
public:
    void _update(float /*delta*/) override {}
};
class Heir : public Ear<'h'> {};
class Shy : public rmp::Object {
private:
    // As a game writes it that keeps its hooks to itself.
    // NOLINTNEXTLINE(misc-override-with-different-visibility): what this is about
    void _input(const Event &event) override { heard("y", event); }
};
static_assert(!rmp::detail::HEARS_INPUT<rmp::Object, rmp::Object>);
static_assert(!rmp::detail::HEARS_INPUT<Deaf, rmp::Object>);
static_assert(rmp::detail::HEARS_INPUT<Heir, rmp::Object>);
static_assert(rmp::detail::HEARS_INPUT<Shy, rmp::Object>);
static_assert(!std::is_copy_constructible_v<Event> && !std::is_copy_assignable_v<Event>);
} // namespace

TEST_SUITE("input: who listens") {
    TEST_CASE("an _input() that is inherited, or private, is an _input()") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        stage.spawn<Deaf>();
        CHECK_FALSE(rmp::objects::detail::has_listeners(stage));
        stage.spawn<Heir>();
        stage.spawn<Shy>();
        CHECK(rmp::objects::detail::has_listeners(stage));
        hold(KEY_A);
        run_frame();
        CHECK(take_log() == "y+k65 h+k65 s+k65");
    }
}

TEST_SUITE("input: a tap shorter than a frame") {
    TEST_CASE("a key: pressed and released in the one frame, and not held") {
        const Fixture fix;
        Fixture::start();
        std::string jump;
        std::string space;
        test.update = [&] {
            jump = polled(rmp::input::just_pressed("jump"),
                          rmp::input::just_released("jump"), rmp::input::pressed("jump"));
            space = polled(rmp::input::just_pressed(KEY_SPACE),
                           rmp::input::just_released(KEY_SPACE),
                           rmp::input::pressed(KEY_SPACE));
        };
        queue(KEY_SPACE);
        run_frame();
        CHECK(take_log() == "s+k32 s-k32");
        CHECK(jump == "du");
        CHECK(space == "du");
        CHECK(rmp::input::just_pressed() == Binding{ Device::KEY, KEY_SPACE, 0 });
        run_frame(); // and over
        CHECK(take_log().empty());
        CHECK(jump.empty());
        CHECK(space.empty());
        // An ordinary press is queued as well, and is one press.
        queue(KEY_SPACE);
        hold(KEY_SPACE);
        run_frame();
        CHECK(take_log() == "s+k32");
        CHECK(jump == "dh");
        // Let go and pressed again before anybody looked.
        queue(KEY_SPACE);
        run_frame();
        CHECK(take_log() == "s-k32 s+k32");
        CHECK(jump == "duh");
        CHECK(space == "duh");
        // The same, three times, and up at the end.
        queue(KEY_SPACE);
        queue(KEY_SPACE);
        queue(KEY_SPACE);
        hold(KEY_SPACE, false);
        run_frame();
        CHECK(take_log() == "s-k32 s+k32 s-k32 s+k32 s-k32 s+k32 s-k32");
        CHECK(jump == "du");
    }

    TEST_CASE("under another key of the same action it starts nothing") {
        const Fixture fix;
        Fixture::start();
        std::string jump;
        test.update = [&] {
            jump = polled(rmp::input::just_pressed("jump"),
                          rmp::input::just_released("jump"), rmp::input::pressed("jump"));
        };
        test.scene = [](const Event &event) {
            if (event.just_pressed(KEY_W)) CHECK_FALSE(event.just_pressed("jump"));
            if (event.just_released(KEY_W)) CHECK_FALSE(event.just_released("jump"));
        };
        hold(KEY_SPACE);
        run_frame();
        take_log();
        queue(KEY_W);
        run_frame();
        CHECK(take_log() == "s+k87 s-k87");
        CHECK(jump == "h");
    }

    TEST_CASE("keys come in the order they went down") {
        const Fixture fix;
        Fixture::start();
        queue(KEY_Z);
        queue(KEY_A);
        hold(KEY_A);
        queue(KEY_M);
        run_frame();
        CHECK(take_log() == "s+k90 s+k65 s+k77 s-k77 s-k90");
    }

    TEST_CASE("a click, and what on_click makes of it") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        int clicks = 0;
        int drags = 0;
        // Something to click, and nothing to draw: there is no window.
        rmp::Object &card = stage.spawn({ .position = { 100, 100 } });
        card.collider = rmp::rect({ 40, 40 });
        card.on_click([&clicks](rmp::Object &) { ++clicks; });
        card.on_drag([&drags](rmp::Object &, Vector2) { ++drags; });
        feed.devices.pointer = { 100, 100 };
        feed.pointer = { 100, 100 };
        feed.devices.clicks[MOUSE_BUTTON_LEFT] = 1;
        run_frame();
        CHECK(take_log() == "s+m0 s-m0");
        CHECK(clicks == 1);
        run_frame();
        CHECK(clicks == 1);
        // Down, held a frame, and then up and down between two frames: the
        // first press is a click and the second is still held.
        feed.devices.clicks[MOUSE_BUTTON_LEFT] = 1;
        hold(MOUSE_BUTTON_LEFT);
        run_frame();
        CHECK(clicks == 1);
        feed.devices.clicks[MOUSE_BUTTON_LEFT] = 1;
        run_frame();
        CHECK(clicks == 2);
        hold(MOUSE_BUTTON_LEFT, false);
        run_frame();
        CHECK(clicks == 3);
        // A tap somewhere else is nobody's.
        feed.devices.pointer = { 400, 400 };
        feed.pointer = { 400, 400 };
        feed.devices.clicks[MOUSE_BUTTON_LEFT] = 1;
        run_frame();
        CHECK(clicks == 3);
        CHECK(drags == 0);
    }

    TEST_CASE("a queue of nonsense is no press") {
        const Fixture fix;
        Fixture::start();
        feed.devices.queued = 1000;
        feed.devices.queue.fill(-7);
        feed.devices.queue[3] = 9000;
        feed.devices.queue[4] = 0;
        run_frame();
        CHECK(take_log().empty());
        feed.devices.queued = -4;
        run_frame();
        CHECK(take_log().empty());
        feed.devices.clicks.fill(255);
        run_frame(); // 255 presses of eight buttons, and their releases
        const std::string log = take_log();
        CHECK(std::ranges::count(log, '+') == 255 * 8);
        CHECK(std::ranges::count(log, '-') == 255 * 8);
    }
}

TEST_SUITE("input: the pointer over more than one scene") {
    TEST_CASE("one press is one object's, whichever scenes run") {
        // Issue #149. Each scene that ran looked for what was under the pointer, and the
        // press was the one's that looked last -- the scene on top's, unless it was
        // let through, and then what was held heard of each move twice.
        for (const bool through : { false, true }) {
            CAPTURE(through);
            const Fixture fix;
            Stage &stage = Fixture::start();
            std::string said;
            const auto card = [&said](rmp::Scene &scene, Vector2 at,
                                      const std::string &name) {
                rmp::Object &made = scene.spawn({ .position = at });
                made.collider = rmp::rect({ 40, 40 });
                made.on_click([&said, name](rmp::Object &) { said += name; });
                made.on_drag([&said, name](rmp::Object &self, Vector2 moved) {
                    said += name + std::to_string(static_cast<int>(moved.x));
                    self.position.x += moved.x;
                });
            };
            card(stage, { 100, 100 }, "low");
            card(stage, { 300, 100 }, "alone");
            auto &above = Fixture::push<Above>();
            above.updates_below = true;
            above.input_below = through;
            card(above, { 100, 100 }, "top");
            const auto pointer_at = [](float px) {
                feed.devices.pointer = { px, 100 };
                feed.pointer = { px, 100 };
            };
            pointer_at(100);
            run_frame();
            hold(MOUSE_BUTTON_LEFT);
            run_frame();
            pointer_at(105);
            run_frame();
            CHECK(std::exchange(said, std::string{}) == "top5");
            run_frame(); // held still
            CHECK(said.empty());
            hold(MOUSE_BUTTON_LEFT, false);
            run_frame();
            CHECK(std::exchange(said, std::string{}) == "top");
            // A tap shorter than a frame is one, too.
            feed.devices.clicks[MOUSE_BUTTON_LEFT] = 1;
            run_frame();
            CHECK(std::exchange(said, std::string{}) == "top");

            // Where the one on top has nothing, it is the one below's, if it is let
            // through -- and that one is not held by both of them either.
            pointer_at(300);
            hold(MOUSE_BUTTON_LEFT);
            run_frame();
            pointer_at(310);
            run_frame();
            CHECK(std::exchange(said, std::string{}) == (through ? "alone10" : ""));
            hold(MOUSE_BUTTON_LEFT, false);
            run_frame();
            CHECK(std::exchange(said, std::string{}) == (through ? "alone" : ""));
        }
    }

    TEST_CASE("each scene's camera says where in it the pointer is") {
        const Fixture fix;
        Stage &stage = Fixture::start();
        int low = 0;
        rmp::Object &far = stage.spawn({ .position = { 5000, 5000 } });
        far.collider = rmp::rect({ 10, 10 });
        far.on_click([&low](rmp::Object &) { ++low; });
        Vector2 moved{};
        far.on_drag([&moved](rmp::Object &, Vector2 by) { moved = by; });
        stage.camera.position = { 5000, 5000 };
        stage.camera.zoom = 2;
        auto &above = Fixture::push<Above>();
        above.updates_below = true;
        above.input_below = true;
        const Vector2 at = stage.camera.to_screen({ 5000, 5000 });
        feed.devices.pointer = at;
        feed.pointer = { at.x, at.y };
        run_frame();
        hold(MOUSE_BUTTON_LEFT);
        run_frame();
        feed.devices.pointer.x += 4;
        run_frame();
        CHECK(moved.x == doctest::Approx(2)); // half as far in the world
        hold(MOUSE_BUTTON_LEFT, false);
        run_frame();
        CHECK(low == 1);
    }

    TEST_CASE("what a menu is opened over is let go of") {
        // Held in the scene below when the menu that stops the pointer came up: it is
        // dragged no further, and the release is no click of its.
        const Fixture fix;
        Stage &stage = Fixture::start();
        std::string said;
        rmp::Object &card = stage.spawn({ .position = { 100, 100 } });
        card.collider = rmp::rect({ 40, 40 });
        card.on_click([&said](rmp::Object &) { said += "click"; });
        card.on_drag([&said](rmp::Object &, Vector2) { said += "drag"; });
        feed.devices.pointer = { 100, 100 };
        feed.pointer = { 100, 100 };
        run_frame();
        hold(MOUSE_BUTTON_LEFT);
        run_frame();
        for (const bool updates : { true, false }) {
            CAPTURE(updates);
            auto &above = Fixture::push<Above>();
            above.updates_below = updates;
            above.input_below = false;
            run_frame();
            feed.devices.pointer.x += 3;
            run_frame();
            rmp::Scene::pop();
            run_frame();
            run_frame();
            CHECK(said.empty());
        }
        hold(MOUSE_BUTTON_LEFT, false);
        run_frame();
        CHECK(said.empty());
        // And the next press is a press.
        hold(MOUSE_BUTTON_LEFT);
        run_frame();
        hold(MOUSE_BUTTON_LEFT, false);
        run_frame();
        CHECK(said == "click");
    }
}

TEST_SUITE("input: sticks and triggers") {
    TEST_CASE("half a stick is pressed past the dead zone, and let go under it") {
        const Fixture fix;
        Fixture::start();
        rmp::input::set_deadzone(0.2f);
        float &x = feed.devices.axes[GAMEPAD_AXIS_LEFT_X];
        std::vector<std::string> said;
        test.scene = [&said](const Event &event) {
            std::string s;
            if (event.just_pressed("left")) s += "left+";
            if (event.just_released("left")) s += "left-";
            if (event.just_pressed("right")) s += "right+";
            if (event.just_released("right")) s += "right-";
            said.push_back(s);
        };
        using Said = std::vector<std::string>;
        x = 0.19f;
        run_frame();
        CHECK(std::exchange(said, Said{}).empty());
        x = 0.21f;
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "right+" });
        CHECK(take_log() == "s+a0+");
        x = 0.9f; // further, and nothing happens
        run_frame();
        CHECK(std::exchange(said, Said{}).empty());
        x = -0.9f; // to the other end in a frame: through the middle
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "right-", "left+" });
        x = 0.05f;
        run_frame();
        CHECK(std::exchange(said, Said{}) == Said{ "left-" });
    }

    TEST_CASE("from one end to the other in a frame, an action of both halves is held") {
        const Fixture fix;
        Fixture::start();
        rmp::input::action("sideways", rmp::input::stick(GAMEPAD_AXIS_LEFT_X, -1),
                           rmp::input::stick(GAMEPAD_AXIS_LEFT_X, 1));
        std::string told;
        std::string asked;
        test.scene = [&told](const Event &event) {
            if (event.just_pressed("sideways")) told += 'd';
            if (event.just_released("sideways")) told += 'u';
        };
        test.update = [&asked] {
            asked = polled(rmp::input::just_pressed("sideways"),
                           rmp::input::just_released("sideways"),
                           rmp::input::pressed("sideways"));
        };
        feed.devices.axes[GAMEPAD_AXIS_LEFT_X] = 1;
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "d");
        CHECK(asked == "dh");
        feed.devices.axes[GAMEPAD_AXIS_LEFT_X] = -1;
        run_frame();
        CHECK(told.empty());
        CHECK(asked == "h"); // and the two never disagree
    }

    TEST_CASE("a tap of something else is nothing to an action that is held") {
        // Issue #146. A frame with a tap in it has edges the state does not show, and
        // every action was then asked of the list of what happened -- where a stick
        // that changed ends is let go before it is pushed.
        const Fixture fix;
        Fixture::start();
        rmp::input::action("sideways", rmp::input::stick(GAMEPAD_AXIS_LEFT_X, -1),
                           rmp::input::stick(GAMEPAD_AXIS_LEFT_X, 1));
        rmp::input::action("either", rmp::input::stick(GAMEPAD_AXIS_LEFT_X, -1),
                           rmp::input::stick(GAMEPAD_AXIS_LEFT_X, 1), KEY_J);
        std::string told;
        std::string asked;
        test.scene = [&told](const Event &event) {
            for (const std::string_view name : { "sideways", "either" }) {
                if (event.just_pressed(name)) told += std::string(1, name[0]) + "d ";
                if (event.just_released(name)) told += std::string(1, name[0]) + "u ";
            }
        };
        test.update = [&asked] {
            const auto of = [](const std::string_view name) {
                return polled(rmp::input::just_pressed(name),
                              rmp::input::just_released(name), rmp::input::pressed(name));
            };
            asked = of("sideways") + " " + of("either");
        };
        float &x = feed.devices.axes[GAMEPAD_AXIS_LEFT_X];
        x = -1;
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "sd ed ");
        CHECK(asked == "dh dh");
        // A key nothing is bound to, one that another action is, one of the action's
        // own, a click, and all of it at once -- each while the stick goes over.
        for (int which = 0; which < 5; ++which) {
            CAPTURE(which);
            x = -x;
            if (which == 0 || which == 4) queue(KEY_P);
            if (which == 1 || which == 4) queue(KEY_SPACE);
            if (which == 2 || which == 4) queue(KEY_J);
            if (which == 3 || which == 4) feed.devices.clicks[MOUSE_BUTTON_LEFT] = 1;
            run_frame();
            CHECK(told.empty());
            CHECK(asked == "h h");
        }
        // The tap is still what it is to whoever it is for.
        x = 0;
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "su eu ");
        queue(KEY_J);
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "ed eu ");
        CHECK(asked == " du");
        // And beside one that is let go, or pushed, it hides neither.
        queue(KEY_P);
        x = 1;
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "sd ed ");
        CHECK(asked == "dh dh");
        queue(KEY_P);
        x = 0;
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "su eu ");
        CHECK(asked == "u u");
    }

    TEST_CASE("two sticks change ends at once, and an action of half of each is held") {
        // Nightly finding #127. Half of the stick looked at first came up before half of
        // the other went down, and the action was let go and pressed again.
        const Fixture fix;
        Fixture::start();
        rmp::input::action("push", rmp::input::stick(GAMEPAD_AXIS_LEFT_X, 1),
                           rmp::input::stick(GAMEPAD_AXIS_LEFT_Y, 1));
        std::string told;
        std::string asked;
        test.scene = [&told](const Event &event) {
            if (event.just_pressed("push")) told += 'd';
            if (event.just_released("push")) told += 'u';
        };
        test.update = [&asked] {
            asked =
                polled(rmp::input::just_pressed("push"),
                       rmp::input::just_released("push"), rmp::input::pressed("push"));
        };
        float &x = feed.devices.axes[GAMEPAD_AXIS_LEFT_X];
        float &y = feed.devices.axes[GAMEPAD_AXIS_LEFT_Y];
        x = 1;
        y = -1;
        run_frame();
        CHECK(std::exchange(told, std::string{}) == "d");
        CHECK(asked == "dh");
        for (const float end : { -1.0f, 1.0f }) { // each of the two lets go once
            CAPTURE(end);
            x = end;
            y = -end;
            run_frame();
            CHECK(told.empty());
            CHECK(asked == "h");
        }
        x = 0;
        run_frame();
        CHECK(told == "u");
        CHECK(asked == "u");
    }

    TEST_CASE("a trigger at rest is not a press, and pulled it is") {
        const Fixture fix;
        Fixture::start();
        float &trigger = feed.devices.axes[GAMEPAD_AXIS_RIGHT_TRIGGER];
        trigger = -1; // the gamepad is plugged in
        run_frame();
        CHECK(take_log().empty());
        CHECK_FALSE(rmp::input::just_pressed().has_value());
        CHECK_FALSE(rmp::input::using_gamepad());
        trigger = 0.8f;
        run_frame();
        CHECK(take_log() == "s+a5+");
        CHECK(rmp::input::just_pressed() ==
              rmp::input::stick(GAMEPAD_AXIS_RIGHT_TRIGGER, 1));
        trigger = -1;
        run_frame();
        CHECK(take_log() == "s-a");
    }
}

TEST_SUITE("input: what was pressed, the wheel, and whose hands") {
    TEST_CASE("the new key of an action is whatever is pressed next") {
        const Fixture fix;
        Fixture::start();
        run_frame();
        CHECK_FALSE(rmp::input::just_pressed().has_value());
        hold(GAMEPAD_BUTTON_LEFT_TRIGGER_1);
        run_frame();
        // Not value_or(): inlined into a release, it is one comparison of the eight bytes the
        // answer comes back in, a Binding's byte of padding among them. What it chooses never
        // depends on that one, and memcheck has no way to know.
        const std::optional<Binding> pressed = rmp::input::just_pressed();
        REQUIRE(pressed.has_value());
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): required just above
        const Binding chosen = *pressed;
        CHECK(chosen == Binding{ Device::PAD_BUTTON, GAMEPAD_BUTTON_LEFT_TRIGGER_1, 0 });
        rmp::input::action("jump", chosen);
        CHECK(rmp::input::just_pressed("jump"));
        run_frame(); // still down, and no longer new
        CHECK_FALSE(rmp::input::just_pressed().has_value());
        hold(GAMEPAD_BUTTON_LEFT_TRIGGER_1, false);
        run_frame(); // a release is not a press
        CHECK_FALSE(rmp::input::just_pressed().has_value());
        take_log();
        // Kept in a save and written back by hand, with a sign no key has.
        rmp::input::action("jump",
                           Binding{ .device = Device::KEY, .code = KEY_J, .sign = 1 });
        rmp::input::action("left", Binding{ Device::PAD_AXIS, GAMEPAD_AXIS_LEFT_X, -7 });
        test.scene = [](const Event &event) {
            CHECK((event.just_pressed("jump") || event.just_pressed("left")));
        };
        hold(KEY_J);
        feed.devices.axes[GAMEPAD_AXIS_LEFT_X] = -1;
        run_frame();
        CHECK(take_log() == "s+k74 s+a0-");
    }

    TEST_CASE("the wheel is an event with a size, and wheel() is the frame's") {
        const Fixture fix;
        Fixture::start();
        std::vector<float> turned;
        test.scene = [&turned](const Event &event) {
            turned.push_back(event.wheel());
            CHECK_FALSE(event.just_pressed().has_value());
            CHECK_FALSE(event.just_released(KEY_NULL));
            CHECK_FALSE(event.just_pressed("jump"));
        };
        feed.devices.wheel = -1.5f;
        run_frame();
        CHECK(rmp::input::wheel() == -1.5f);
        run_frame();
        CHECK(rmp::input::wheel() == 0);
        CHECK(turned == std::vector<float>{ -1.5f });
        feed.devices.wheel = std::numeric_limits<float>::quiet_NaN();
        run_frame();
        CHECK(rmp::input::wheel() == 0);
        CHECK(turned.size() == 1);
        feed.devices.wheel = 1;
        rmp::input::detail::set_layer_input(false);
        run_frame();
        rmp::input::detail::set_layer_input(false);
        CHECK(rmp::input::wheel() == 0); // a layer that input cannot reach
        rmp::input::detail::set_layer_input(true);
        CHECK(rmp::input::wheel() == 1);
    }

    TEST_CASE("using_gamepad() is the last one touched") {
        const Fixture fix;
        Fixture::start();
        CHECK_FALSE(rmp::input::using_gamepad());
        hold(GAMEPAD_BUTTON_RIGHT_FACE_UP);
        run_frame();
        CHECK(rmp::input::using_gamepad());
        run_frame();
        CHECK(rmp::input::using_gamepad());
        feed.devices.pointer = { 3, 3 }; // the desk shook
        run_frame();
        CHECK(rmp::input::using_gamepad());
        feed.devices.pointer = { 3, 7 };
        run_frame();
        CHECK_FALSE(rmp::input::using_gamepad());
        feed.devices.axes[GAMEPAD_AXIS_LEFT_Y] = 1;
        run_frame();
        CHECK(rmp::input::using_gamepad());
        hold(KEY_A);
        run_frame();
        CHECK_FALSE(rmp::input::using_gamepad());
        feed.devices.axes[GAMEPAD_AXIS_LEFT_Y] = 0;
        run_frame();
        CHECK(rmp::input::using_gamepad());
        feed.devices.wheel = 1;
        run_frame();
        CHECK_FALSE(rmp::input::using_gamepad());
    }
}

TEST_SUITE("input: the interface first") {
    Clay_Vector2 centre_of(const std::string_view label) {
        Clay_BoundingBox box{};
        REQUIRE(rmp::ui::detail::bounds_of(label, 0, 0, &box));
        return Clay_Vector2{ box.x + box.width / 2, box.y + box.height / 2 };
    }
    void point_at(const Clay_Vector2 where) {
        feed.pointer = where;
        feed.devices.pointer = { where.x, where.y };
    }
    void left(const bool down) {
        hold(MOUSE_BUTTON_LEFT, down);
        feed.down = down;
    }

    TEST_CASE("a press on a button is the button's, and so is its release") {
        const Fixture fix;
        Fixture::start<Panel>();
        run_frame();
        point_at(centre_of("Play"));
        left(true);
        run_frame();
        CHECK(take_log().empty());
        CHECK_FALSE(rmp::input::just_pressed().has_value()); // nor "any key"
        point_at({ 5, 5 }); // slid off before letting go
        left(false);
        run_frame();
        CHECK(take_log().empty());
        // The other way round: pressed in the world, let go over the button.
        left(true);
        run_frame();
        CHECK(take_log() == "s+m0");
        point_at(centre_of("Play"));
        bool released = false;
        test.scene = [&released](const Event &event) {
            released = event.just_released("fire");
        };
        left(false);
        run_frame();
        CHECK(take_log() == "s-m0");
        CHECK(released);
        // The wheel over a control, and off it.
        feed.devices.wheel = 1;
        run_frame();
        CHECK(take_log().empty());
        CHECK(rmp::input::wheel() == 0);
        point_at({ 5, 5 });
        feed.devices.wheel = 1;
        run_frame();
        CHECK(take_log() == "swheel+");
    }

    TEST_CASE("what is typed into a field is the field's") {
        const Fixture fix;
        Fixture::start<Panel>();
        run_frame();
        hold(KEY_W); // held from before: its release is the game's
        run_frame();
        CHECK(take_log() == "s+k87");
        point_at(centre_of("Name"));
        left(true);
        run_frame();
        left(false);
        run_frame();
        run_frame();
        REQUIRE(rmp::ui::wants_keyboard());
        take_log();
        hold(KEY_A);
        queue(KEY_A);
        queue(KEY_B);
        run_frame();
        CHECK(take_log().empty());
        hold(KEY_W, false);
        hold(KEY_A, false);
        run_frame();
        CHECK(take_log() == "s-k87");
    }
}
