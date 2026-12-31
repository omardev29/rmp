// ===========================================================================
// What one part of the interface does to another: a press that follows a press, a
// focus whose control is gone, a list inside a list, a kept button under a scene
// that covers it. Each driver is a frame of rmp::ui with the pointer, the keys and
// the clock given by the test; nothing is drawn.
// ===========================================================================

#include "doctest.h"

#include "../src/rmp/internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/ui/internal.h"
#include "../src/rmp/ui/ui_internal.h"

#include <rmp/input.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace u = rmp::ui;
namespace d = rmp::ui::detail;
namespace scenes = rmp::scenes::detail;

// NOLINTBEGIN(custom-rmp-raw-pointer): Clay's signature, not ours to choose
Clay_Dimensions measure_stub(Clay_StringSlice text, Clay_TextElementConfig * /*config*/,
                             void * /*user*/) {
    // NOLINTEND(custom-rmp-raw-pointer)
    return Clay_Dimensions{ 8.0f * static_cast<float>(text.length), 16.0f };
}

constexpr Clay_Vector2 NOWHERE{ 790, 590 };

struct {
    d::NavState nav{};
    Clay_Vector2 at = NOWHERE;
    bool down = false;
} feed;

struct Ui {
    Ui() {
        scenes::shutdown();
        feed = {};
        rmp::input::detail::reset();
        d::set_measure_provider(measure_stub);
        d::set_pointer_provider([](Clay_Vector2 &at, bool &down) {
            at = feed.at;
            down = feed.down;
        });
        d::set_nav_provider([](d::NavState &out) { out = feed.nav; });
        d::set_test_viewport(800, 600);
        clear();
    }
    Ui(const Ui &) = delete;
    Ui &operator=(const Ui &) = delete;
    ~Ui() {
        scenes::shutdown();
        feed = {};
        clear();
        rmp::input::detail::reset();
        d::set_measure_provider(d::measure_with_raylib);
        d::set_pointer_provider(d::pointer_from_raylib);
        d::set_nav_provider(d::nav_from_raylib);
        d::set_test_viewport(0, 0);
    }

private:
    static void clear() {
        u::focus("");
        d::set_focus_visible(false);
        for (int i = 0; i < 3; ++i) {
            u::begin();
            u::end();
        }
        (void)d::take_game_keys();
    }
};

Clay_BoundingBox box_of(std::string_view id) {
    const auto drawn = d::drawn_box(d::peek_element_id(id, 0, 0).id);
    REQUIRE(drawn);
<<<<<<< HEAD
    return drawn->box;
=======
    return drawn.value_or(d::DrawnBox{}).box;
>>>>>>> ccr-efc98317-t8ebp2-cd
}

Clay_Vector2 centre(std::string_view id) {
    const Clay_BoundingBox box = box_of(id);
    return Clay_Vector2{ box.x + box.width / 2, box.y + box.height / 2 };
}

std::string focused() { return std::string(u::focused()); }

} // namespace

// ---------------------------------------------------------------------------
// The pointer
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Ui, "ui together: a click is a press and its own release") {
    // Pressed on Buy and let go of outside; then pressed outside and let go of over
    // Buy, at once or `idle` frames later. Neither is a click; one that is follows.
    for (const int kind : { 0, 1, 2 }) {
        for (const int idle : { 0, 1, 3 }) {
            CAPTURE(kind);
            CAPTURE(idle);
            int clicks = 0;
            float volume = 0.5f;
            u::Button kept{ .text = "Buy" };
            const auto frame = [&](Clay_Vector2 at, bool down) {
                feed.at = at;
                feed.down = down;
                u::begin();
                if (kind == 0 && u::button("Buy")) ++clicks;
                if (kind == 1 && kept.show()) ++clicks;
                if (kind == 2 && u::slider("Buy", volume, 0, 1)) ++clicks;
                u::end();
            };
            feed.nav = {};
            frame(NOWHERE, false);
            frame(NOWHERE, false);
            const Clay_Vector2 on = centre("Buy");
            frame(on, true);
            frame(NOWHERE, false);
            for (int i = 0; i < idle; ++i) frame(NOWHERE, false);
            clicks = 0;
            const float was = volume;
            frame(NOWHERE, true);
            frame({ NOWHERE.x - 5, NOWHERE.y }, true);
<<<<<<< HEAD
            CHECK(volume == was); // a slider the last press had is not dragged by this one
=======
            CHECK(volume ==
                  was); // a slider the last press had is not dragged by this one
>>>>>>> ccr-efc98317-t8ebp2-cd
            frame(on, false);
            CHECK(clicks == 0);
            frame(on, false);
            if (kind != 2) {
                frame(on, true);
                frame(on, false);
                CHECK(clicks == 1);
            }
            frame(NOWHERE, false);
        }
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: what an outer list hides takes no press") {
    struct Row {
        float outer;
        float inner;
        bool seen;
    };
    for (const Row &row : { Row{ 100, 300, false }, Row{ 300, 100, false },
                            Row{ 300, 300, true }, Row{ 100, 100, false } }) {
        CAPTURE(row.outer);
        CAPTURE(row.inner);
        int clicks = 0;
        const auto frame = [&](bool down) {
            feed.down = down;
            u::begin({ .focus_first = false });
            u::scroll({ .width = 360, .height = row.outer, .id = "Outer" }, [&] {
                u::scroll({ .width = 270, .height = row.inner, .id = "Inner" }, [&] {
<<<<<<< HEAD
                    for (const char *name : { "A", "B", "C" }) u::button(name);
=======
                    for (const std::string_view name : { "A", "B", "C" }) u::button(name);
>>>>>>> ccr-efc98317-t8ebp2-cd
                    if (u::button("Buy")) ++clicks;
                });
            });
            u::end();
        };
        feed.at = NOWHERE;
        frame(false);
        frame(false);
        feed.at = centre("Buy");
        frame(false);
        // The game has the pointer where the interface shows nothing; over what the
        // outer list shows it is the list's, whatever is or is not there.
        const Clay_BoundingBox outer = box_of("Outer");
        CHECK(d::pointer_claimed_now() == (feed.at.y <= outer.y + outer.height));
        frame(true);
        frame(false);
        CHECK(clicks == (row.seen ? 1 : 0));
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: an open list out of its scroll areas is pressed") {
    // The one that floats: nothing around it cuts it, one list deep or two.
    for (const int depth : { 1, 2 }) {
        CAPTURE(depth);
        int chosen = 0;
        const auto frame = [&](Clay_Vector2 at, bool down) {
            feed.at = at;
            feed.down = down;
            u::begin({ .focus_first = false });
            const auto inside = [&] {
                u::dropdown("Size", chosen, { "small", "medium", "large", "huge" });
            };
            u::scroll({ .width = 360, .height = 60, .id = "Outer" }, [&] {
                if (depth == 1) {
                    inside();
                } else {
                    u::scroll({ .width = 300, .height = 200, .id = "Inner" }, inside);
                }
            });
            u::end();
        };
        frame(NOWHERE, false);
        frame(NOWHERE, false);
        frame(centre("Size"), true);
        frame(centre("Size"), false);
        frame(NOWHERE, false);
        // The last of the four, which is well below the areas it was described in.
        const auto item =
            d::drawn_box(d::peek_sub_id(d::peek_element_id("Size", 0, 0), 4).id);
        REQUIRE(item);
<<<<<<< HEAD
        CHECK(item->box.y > box_of("Outer").y + box_of("Outer").height);
        const Clay_Vector2 last{ item->box.x + item->box.width / 2,
                                 item->box.y + item->box.height / 2 };
=======
        const Clay_BoundingBox at = item.value_or(d::DrawnBox{}).box;
        CHECK(at.y > box_of("Outer").y + box_of("Outer").height);
        const Clay_Vector2 last{ at.x + at.width / 2, at.y + at.height / 2 };
>>>>>>> ccr-efc98317-t8ebp2-cd
        frame(last, false);
        CHECK(d::pointer_claimed_now());
        frame(last, true);
        frame(last, false);
        CHECK(chosen == 3);
        feed.down = false;
        frame(NOWHERE, false);
    }
}

// ---------------------------------------------------------------------------
// The focus
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Ui, "ui together: a focus nobody has is nobody's name") {
    for (const bool hud : { true, false }) {
        CAPTURE(hud);
        u::focus("");
        int clicks = 0;
        const auto frame = [&](bool enter) {
            feed.nav = {};
            feed.nav.activate = feed.nav.submit = enter;
            u::begin({ .focus_first = !hud });
            if (u::button("Inventory")) ++clicks;
            u::end();
        };
        frame(false);
        CHECK(focused() == (hud ? "" : "Inventory"));
        u::focus("Absent");
        CHECK(focused() == "Absent"); // asked for, until a frame says that there is none
        frame(false);
        CHECK(focused() == (hud ? "" : "Inventory"));
        CHECK_FALSE(u::wants_keyboard());
        frame(true);
        CHECK(clicks == (hud ? 0 : 1));
        u::focus("Inventory");
        frame(false);
        CHECK(focused() == "Inventory");
        CHECK(u::wants_keyboard() == hud);
        frame(true);
        CHECK(clicks == (hud ? 1 : 2));
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: a control off the screen has no focus") {
    for (const bool another : { false, true }) {
        CAPTURE(another);
        u::focus("");
        const auto frame = [&](float x) {
            d::set_pass_camera(Camera2D{ { x, 300 }, { 0, 0 }, 0, 1 });
            u::begin({ .focus_first = false });
            u::at({ 0, 0 }, [] { u::button("Trade"); });
            if (another) u::button("Map");
            u::end();
        };
        frame(400);
        feed.nav.y = 1;
        feed.nav.tab = true;
        frame(400);
        CHECK(focused() == "Trade");
        CHECK(u::wants_keyboard());
        feed.nav = {};
        for (int i = 0; i < 2; ++i) {
            frame(-200);
            CHECK(focused().empty());
            CHECK_FALSE(u::wants_keyboard());
        }
        frame(400);
        CHECK(focused().empty()); // nor does it come back with nobody asking
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: a menu keeps its focus under what covers it") {
    // Under a pass that takes the input and has nothing to focus, and over a frame
    // with no interface at all; not under one that has its own.
    for (const int kind : { 0, 1, 2 }) {
        CAPTURE(kind);
        u::focus("");
        const auto menu = [](bool input) {
            d::set_pass_input(input);
            u::begin();
<<<<<<< HEAD
            for (const char *name : { "Play", "Options", "Quit" }) u::button(name);
=======
            for (const std::string_view name : { "Play", "Options", "Quit" })
                u::button(name);
>>>>>>> ccr-efc98317-t8ebp2-cd
            u::end();
        };
        const auto frame = [&](bool covered) {
            d::begin_frame();
            if (!covered) menu(true);
            if (covered && kind == 0) {
                menu(false);
                d::set_pass_input(true);
                u::begin();
                u::text("Loading");
                u::end();
            }
            if (covered && kind == 2) {
                menu(false);
                d::set_pass_input(true);
                u::begin();
                u::button("Cancel");
                u::end();
            }
            d::end_frame();
        };
        frame(false);
        u::focus("Quit");
        frame(false);
        REQUIRE(focused() == "Quit");
        for (int i = 0; i < 4; ++i) frame(true);
        CHECK(focused() == (kind == 2 ? "Cancel" : "Quit"));
        frame(false);
        CHECK(focused() == (kind == 2 ? "Play" : "Quit"));
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: focused() is what the control says now") {
    int quits = 0;
    const auto frame = [&](std::string_view says, bool enter) {
        feed.nav = {};
        feed.nav.activate = enter;
        u::begin();
        u::button("Back");
        if (says == "Quit") u::button("Play", { .id = "other" });
        if (u::button(std::string(says), { .id = "main" }) && says == "Quit") ++quits;
        u::end();
    };
    u::focus("main");
    frame("Play", false);
    CHECK(focused() == "Play");
    frame("Quit", false);
    CHECK(focused() == "Quit");
    frame("Quit", true);
    CHECK(quits == 1);
    CHECK(focused() == "Quit");
}

TEST_CASE_FIXTURE(Ui, "ui together: a list shows who gets the focus, each time") {
    // Between the two the focus is nobody's, somebody else's or never left.
    for (const int between : { 0, 1, 2 }) {
        CAPTURE(between);
        u::focus("");
        const std::string list_name = "List" + std::to_string(between);
        bool bought = false;
        const auto frame = [&](bool full, bool enter) {
            feed.nav = {};
            feed.nav.activate = enter;
            u::begin({ .focus_first = false });
            u::scroll({ .width = 300, .height = 140, .id = list_name }, [&] {
                u::button("Start");
                if (!full) return;
                for (int i = 0; i < 10; ++i) u::button("Item" + std::to_string(i));
                if (u::button("Buy")) bought = true;
            });
            u::end();
        };
        const auto shown = [&] {
            const Clay_BoundingBox list = box_of(list_name);
            const Clay_BoundingBox row = box_of("Buy");
            return row.y >= list.y - 0.5f &&
                row.y + row.height <= list.y + list.height + 0.5f;
        };
        frame(true, false);
        CHECK_FALSE(shown());
        u::focus("Buy");
        frame(true, false);
        frame(true, false);
        CHECK(shown());
        if (between < 2) {
            u::focus(between == 0 ? "" : "Start");
            for (int i = 0; i < 4; ++i) frame(false, false);
            u::focus("Buy");
        }
        frame(true, false);
        frame(true, false);
        CHECK(shown());
        frame(true, true);
        CHECK(bought);
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: a list a player moved is left where it is") {
    u::focus("");
    const auto frame = [] {
        u::begin({ .focus_first = false });
        u::scroll({ .width = 300, .height = 140, .id = "List" }, [] {
            for (int i = 0; i < 12; ++i) u::button("Item" + std::to_string(i));
        });
        u::end();
    };
    frame();
    u::focus("Item11");
    frame();
    frame();
    const float brought = box_of("Item0").y;
    // As the wheel does it.
<<<<<<< HEAD
    Clay_ScrollContainerData list =
=======
    const Clay_ScrollContainerData list =
>>>>>>> ccr-efc98317-t8ebp2-cd
        Clay_GetScrollContainerData(d::peek_element_id("List", 0, 0));
    REQUIRE(list.found);
    list.scrollPosition->y = 0;
    for (int i = 0; i < 4; ++i) frame();
    CHECK(box_of("Item0").y > brought + 100);
    CHECK(focused() == "Item11");
}

// ---------------------------------------------------------------------------
// Widgets that are kept, and the scenes over them
// ---------------------------------------------------------------------------

namespace {

struct Log {
    std::string said;
    std::string take() { return std::exchange(said, ""); }
};
Log heard;

struct Menu : rmp::Scene {
    u::Button play{ .text = "Play",
                    .on_click = [] { heard.said += "click "; },
                    .on_hover = [] { heard.said += "hover "; },
                    .on_unhover = [] { heard.said += "unhover "; },
                    .on_press = [] { heard.said += "press "; },
                    .on_release = [] { heard.said += "release "; } };
    void _draw() override {
        u::begin({ .focus_first = false });
        play.show();
        u::end();
    }
};

struct Cover : rmp::Scene {
    Cover() { draws_below = false; }
    void _draw() override {
        u::begin();
        u::button("Close");
        u::end();
    }
};

void run_frame() {
    rmp::input::detail::begin_frame();
    d::begin_frame();
    scenes::update(1.0f / 60);
    scenes::draw();
    d::end_frame();
    scenes::apply_pending();
}

} // namespace

TEST_CASE_FIXTURE(Ui, "ui together: a kept button is what it is when it is shown") {
    for (const int covered : { 0, 1, 2, 3, 60 }) {
        CAPTURE(covered);
        feed.at = NOWHERE;
        feed.down = false;
        scenes::start(std::make_unique<Menu>());
<<<<<<< HEAD
        u::Button &play = static_cast<Menu &>(rmp::Scene::current()).play;
=======
        const u::Button &play = static_cast<Menu &>(rmp::Scene::current()).play;
>>>>>>> ccr-efc98317-t8ebp2-cd
        run_frame();
        run_frame();
        feed.at = centre("Play");
        feed.down = true;
        run_frame();
        CHECK(play.pressed());
        CHECK(play.hovered());
        CHECK(heard.take() == "hover press ");
        if (covered > 0) {
            rmp::Scene::push<Cover>();
            scenes::apply_pending();
        }
        feed.at = NOWHERE;
        feed.down = false;
        for (int i = 0; i < covered; ++i) run_frame();
        if (covered > 0) {
            CHECK(heard.take().empty()); // nobody shows it, and nobody tells it
            rmp::Scene::pop();
            scenes::apply_pending();
        }
        for (int i = 0; i < 5; ++i) run_frame();
        CHECK_FALSE(play.pressed());
        CHECK_FALSE(play.hovered());
        CHECK(heard.take() == "unhover release "); // each once, whatever hid it
        scenes::shutdown();
    }
}

TEST_CASE_FIXTURE(Ui, "ui together: another label is not another button") {
    u::Button play{ .text = "Play",
                    .on_press = [] { heard.said += "press "; },
                    .on_release = [] { heard.said += "release "; } };
    const auto frame = [&] {
        u::begin({ .focus_first = false });
        play.show();
        u::end();
    };
    frame();
    frame();
    feed.at = centre("Play");
    feed.down = true;
    frame();
    CHECK(heard.take() == "press ");
    feed.at = NOWHERE;
    feed.down = false;
    play.text = "Continue";
    for (int i = 0; i < 3; ++i) frame();
    CHECK_FALSE(play.pressed());
    CHECK_FALSE(play.hovered());
    CHECK(heard.take() == "release ");
}

TEST_CASE_FIXTURE(Ui, "ui together: gestures of any kind leave nothing held") {
    // Every order of six frames of a pointer that is up or down, on the button or off
    // it: a click is told only of a press on it let go of on it, and at the end
    // nothing is held.
    for (int gesture = 0; gesture < 4 * 4 * 4 * 4 * 4 * 4; ++gesture) {
        u::Button play{ .text = "Play" };
        int clicks = 0;
        const auto frame = [&](Clay_Vector2 at, bool down) {
            feed.at = at;
            feed.down = down;
            u::begin({ .focus_first = false });
            if (play.show()) ++clicks;
            u::end();
        };
        frame(NOWHERE, false);
        frame(NOWHERE, false);
        const Clay_Vector2 on = centre("Play");
        int expected = 0;
        bool was_down = false;
        bool pressed_on = false;
        int rest = gesture;
        for (int i = 0; i < 6; ++i, rest /= 4) {
            const bool over = (rest & 1) != 0;
            const bool down = (rest & 2) != 0;
            frame(over ? on : NOWHERE, down);
            if (down && !was_down) pressed_on = over;
            if (!down && was_down && over && pressed_on) ++expected;
            was_down = down;
        }
        frame(NOWHERE, false);
        frame(NOWHERE, false);
        CAPTURE(gesture);
        REQUIRE(clicks == expected);
        REQUIRE_FALSE(play.pressed());
        REQUIRE_FALSE(play.hovered());
    }
}
