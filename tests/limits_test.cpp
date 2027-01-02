// Past every limit of src/rmp's own lists. Each holds so many and no more, and a game that asks for
// more goes on: what it loses is small and is said here, and the next frame is as good as any.
//
// Every FixedVector of src/rmp and include/rmp has a test that fills it and asks for one more, with
// `// fills: <file> <what it holds, how many>` over it, in any tests/*.cpp: FrameworkNeverStopsTest
// (tests/configure_test.py) holds them against the sources. Two cannot be filled:
//
// never full: src/rmp/ui/focus.cpp <Entry, MAX_FOCUSABLES>: lists.previous is a copy of lists.current
// never full: src/rmp/ui/internal.h <int, MAX_TYPED>: raylib's own queue of letters holds no more

#include "../src/rmp/behavior/behavior_internal.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/ui/internal.h"

#include <rmp/behavior.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <doctest.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

// --- the interface, with no window -------------------------------------------------------

constexpr float VIEW_W = 4000;
constexpr float VIEW_H = 4000;

// NOLINTBEGIN(custom-rmp-raw-pointer): Clay's signature for a measure function
Clay_Dimensions measure_stub(Clay_StringSlice text, Clay_TextElementConfig *config,
                             void * /*user*/) {
    // NOLINTEND(custom-rmp-raw-pointer)
    const float size = config != nullptr ? static_cast<float>(config->fontSize) : 16.0f;
    return Clay_Dimensions{ static_cast<float>(text.length) * size * 0.5f, size };
}

struct {
    Clay_Vector2 at{ -1, -1 };
    bool down = false;
    rmp::ui::detail::NavState nav;
} player;

void forget_player() {
    player.at = Clay_Vector2{ -1, -1 };
    player.down = false;
    player.nav = {};
}

struct Interface {
    Interface() {
        rmp::scenes::detail::shutdown();
        forget_player();
        rmp::ui::detail::set_measure_provider(measure_stub);
        rmp::ui::detail::set_pointer_provider([](Clay_Vector2 &at, bool &down) {
            at = player.at;
            down = player.down;
        });
        rmp::ui::detail::set_nav_provider(
            [](rmp::ui::detail::NavState &out) { out = player.nav; });
        rmp::ui::detail::set_test_viewport(VIEW_W, VIEW_H);
        rmp::ui::set_scale(1);
        rmp::ui::focus("");
        (void)rmp::ui::detail::take_game_keys();
        rmp::detail::reset_reports_for_tests();
    }
    Interface(const Interface &) = delete;
    Interface &operator=(const Interface &) = delete;
    ~Interface() {
        // What it was asked for went with it: a plain screen is a plain screen.
        rmp::detail::reset_reports_for_tests();
        const int errors = rmp::ui::detail::clay_error_count();
        forget_player();
        for (int frame = 0; frame < 2; ++frame) {
            rmp::ui::begin();
            rmp::ui::button("Plain");
            rmp::ui::end();
        }
        Clay_BoundingBox box{};
        CHECK(rmp::ui::detail::bounds_of("Plain", 0, 0, &box));
        CHECK(box.width > 0);
        CHECK(rmp::ui::detail::claims_complete());
        CHECK_FALSE(rmp::ui::detail::frame_open());
        CHECK(rmp::ui::detail::clay_error_count() == errors);
        CHECK(rmp::detail::report_count() == 0);

        rmp::scenes::detail::shutdown();
        rmp::ui::set_scale(0);
        rmp::ui::focus("");
        rmp::ui::detail::set_focus_visible(false);
        rmp::ui::detail::set_measure_provider(rmp::ui::detail::measure_with_raylib);
        rmp::ui::detail::set_pointer_provider(rmp::ui::detail::pointer_from_raylib);
        rmp::ui::detail::set_nav_provider(rmp::ui::detail::nav_from_raylib);
        rmp::ui::detail::set_test_viewport(0, 0);
    }
};

Clay_BoundingBox box_of(const std::string_view label, const int pass = 0) {
    Clay_BoundingBox box{};
    CAPTURE(std::string(label));
    REQUIRE(rmp::ui::detail::bounds_of(label, 0, pass, &box));
    return box;
}

// The same of a frame of several passes, as the next one remembers it.
bool remembered(const std::string_view label, const int pass) {
    Clay_BoundingBox box{};
    return rmp::ui::detail::bounds_of_id(rmp::ui::detail::peek_element_id(label, 0, pass),
                                         &box) &&
        box.width > 0;
}

Clay_Vector2 middle_of(const Clay_BoundingBox &box) {
    return { box.x + (box.width / 2), box.y + (box.height / 2) };
}

// `count` buttons, twenty to a row. The one that was pressed, or -1.
int buttons(const int first, const int count) {
    int pressed = -1;
    for (int row = 0; row * 20 < count; ++row) {
        rmp::ui::row([&] {
            for (int i = row * 20; i < count && i < (row + 1) * 20; ++i) {
                if (rmp::ui::button("b" + std::to_string(first + i))) pressed = first + i;
            }
        });
    }
    return pressed;
}

int screen_of(const int count) {
    rmp::ui::begin();
    const int pressed = buttons(0, count);
    rmp::ui::end();
    return pressed;
}

// A screen of `many` buttons whose names begin with `name`.
void crowd(const int many, const std::string &name) {
    rmp::ui::begin();
    for (int i = 0; i < many; ++i) (void)rmp::ui::button(name + std::to_string(i));
    rmp::ui::end();
}

bool shown(const std::string &label) {
    Clay_BoundingBox box{};
    return rmp::ui::detail::bounds_of(label, 0, 0, &box) && box.width > 0;
}

template <class Inside> void scrolls(const int deep, const Inside &inside) {
    if (deep == 0) return inside();
    rmp::ui::scroll([&] { scrolls(deep - 1, inside); });
}
template <class Inside> void grids(const int deep, const Inside &inside) {
    if (deep == 0) return inside();
    rmp::ui::grid(2, [&] { rmp::ui::cell([&] { grids(deep - 1, inside); }); });
}
template <class Inside> void overlays(const int deep, const Inside &inside) {
    if (deep == 0) return inside();
    rmp::ui::overlay([&] { overlays(deep - 1, inside); });
}
template <class Inside> void boxes(const int deep, const Inside &inside) {
    if (deep == 0) return inside();
    rmp::ui::at(Vector2{ 500, 500 }, [&] { boxes(deep - 1, inside); });
}

// --- a world -------------------------------------------------------------------------------

class World : public rmp::Scene {
public:
    ~World() override { rmp::objects::detail::release_scene(*this); }
};

struct Objects {
    Objects() { reset(); }
    Objects(const Objects &) = delete;
    Objects &operator=(const Objects &) = delete;
    ~Objects() { reset(); }

private:
    static void reset() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
        rmp::objects::detail::reset_pointer_for_tests();
        rmp::detail::reset_reports_for_tests();
    }
};

void step(const rmp::Scene &scene, const float seconds) {
    rmp::objects::detail::update(scene, seconds);
    rmp::objects::detail::collide(scene);
    rmp::objects::detail::collect();
}

} // namespace

TEST_SUITE("limits: interface") {
    // fills: src/rmp/ui/focus.cpp <Entry, MAX_FOCUSABLES>
    TEST_CASE_FIXTURE(Interface,
                      "more controls than the keys can walk: the rest take a click") {
        constexpr int COUNT = 200;
        constexpr int WALKED = 128;
        for (int frame = 0; frame < 2; ++frame) (void)screen_of(COUNT);
        // Up from the first is the last one that can be walked to, and down again the first.
        rmp::ui::focus("b0");
        (void)screen_of(COUNT);
        CHECK(rmp::ui::focused() == "b0");
        player.nav.y = -1;
        (void)screen_of(COUNT);
        player.nav.y = 0;
        (void)screen_of(COUNT);
        CHECK(rmp::ui::focused() == "b" + std::to_string(WALKED - 1));
        player.nav.y = 1;
        (void)screen_of(COUNT);
        player.nav.y = 0;
        (void)screen_of(COUNT);
        CHECK(rmp::ui::focused() == "b0");
        // And every one of them is still a button, the last one too.
        for (const int which : { 0, WALKED - 1, WALKED, COUNT - 1 }) {
            CAPTURE(which);
            player.at = middle_of(box_of("b" + std::to_string(which)));
            player.down = false;
            CHECK(screen_of(COUNT) == -1);
            player.down = true;
            int pressed = screen_of(COUNT);
            player.down = false;
            if (pressed < 0) pressed = screen_of(COUNT);
            CHECK(pressed == which);
        }
    }

    TEST_CASE_FIXTURE(Interface, "as many controls as the keys can walk are all walked") {
        constexpr int COUNT = 128;
        rmp::ui::focus("b0");
        for (int frame = 0; frame < 2; ++frame) (void)screen_of(COUNT);
        for (int i = 1; i <= COUNT; ++i) {
            player.nav.y = 1;
            (void)screen_of(COUNT);
            player.nav.y = 0;
            (void)screen_of(COUNT);
            CHECK(rmp::ui::focused() == "b" + std::to_string(i % COUNT));
        }
    }

    // fills: src/rmp/ui/context.cpp <BoundsEntry, MAX_BOUNDS>
    // fills: src/rmp/ui/context.cpp <Clay_BoundingBox, MAX_CLAIMS>
    TEST_CASE_FIXTURE(Interface,
                      "more elements in a frame than it remembers the place of") {
        // Passes of one frame, each with what Clay has room for.
        const auto frame = [] {
            rmp::ui::detail::begin_frame();
            for (int pass = 0; pass < 6; ++pass) {
                rmp::ui::begin();
                (void)buttons(pass * 1000, 110);
                rmp::ui::end();
            }
            rmp::ui::detail::end_frame();
        };
        for (int i = 0; i < 3; ++i) frame();
        // Said once, and not once a frame.
        CHECK(rmp::detail::report_count() == 1);
        // What is lost is the last ones' place, and the interface knows it is not all there.
        CHECK_FALSE(rmp::ui::detail::claims_complete());
        rmp::ui::detail::begin_frame();
        CHECK(remembered("b0", 0));
        CHECK(remembered("b2000", 2));
        CHECK_FALSE(remembered("b5109", 5));
        rmp::ui::detail::end_frame();
    }

    // Over [ui] max_elements (512) a frame's interface is not laid out. It was every later
    // one that was not, either: Clay's element map, full once, was full for good.
    TEST_CASE_FIXTURE(Interface,
                      "a frame over max_elements is that frame's trouble alone") {
        for (const int many : { 600, 2000 }) {
            CAPTURE(many);
            rmp::detail::reset_reports_for_tests();
            crowd(many, "big");
            // It, and that so many names are more than it numbers.
            const int reports = rmp::detail::report_count();
            CHECK(reports > 0);
            CHECK_FALSE(shown("big0"));
            for (int frame = 0; frame < 3; ++frame) {
                crowd(3, "small");
                CHECK(shown("small0"));
                CHECK(shown("small2"));
            }
            CHECK(rmp::detail::report_count() == reports);
        }
    }

    TEST_CASE_FIXTURE(Interface, "frames over max_elements, again and again") {
        for (int turn = 0; turn < 60; ++turn) {
            CAPTURE(turn);
            for (int big = 0; big <= turn % 4; ++big)
                crowd(520 + (turn * 7), "big" + std::to_string(turn));
            crowd(4, "small" + std::to_string(turn));
            REQUIRE(shown("small" + std::to_string(turn) + "3"));
        }
    }

    TEST_CASE_FIXTURE(Interface, "every number of elements around the limit") {
        bool refused = false;
        for (int many = 150; many < 280; ++many) {
            CAPTURE(many);
            const int before = rmp::ui::detail::clay_error_count();
            crowd(many, "n");
            const bool over = rmp::ui::detail::clay_error_count() != before;
            CHECK(shown("n0") == !over);
            // Once over, every greater number is over: nothing is left from the one before.
            CHECK((over || !refused));
            refused = refused || over;
            crowd(2, "after");
            REQUIRE(shown("after1"));
        }
        CHECK(refused);
    }

    TEST_CASE_FIXTURE(Interface, "screens of other names, one after another, for ever") {
        const int before = rmp::ui::detail::clay_error_count();
        for (int screen = 0; screen < 400; ++screen) {
            crowd(20, "screen" + std::to_string(screen) + "_");
            REQUIRE(shown("screen" + std::to_string(screen) + "_19"));
        }
        CHECK(rmp::ui::detail::clay_error_count() == before);
    }

    TEST_CASE_FIXTURE(Interface, "two scenes that go over the limit together") {
        rmp::ui::detail::begin_frame();
        for (int pass = 0; pass < 2; ++pass) {
            rmp::ui::begin();
            for (int i = 0; i < 180; ++i) rmp::ui::text("x");
            rmp::ui::end();
        }
        rmp::ui::detail::end_frame();
        for (int frame = 0; frame < 2; ++frame) {
            rmp::ui::detail::begin_frame();
            for (int pass = 0; pass < 2; ++pass) {
                rmp::ui::begin();
                rmp::ui::button(pass == 0 ? "Below" : "Above");
                rmp::ui::end();
                CHECK(box_of(pass == 0 ? "Below" : "Above", pass).width > 0);
            }
            rmp::ui::detail::end_frame();
        }
    }

    TEST_CASE_FIXTURE(Interface, "a button works right after a frame over the limit") {
        crowd(1, "go");
        player.at = middle_of(box_of("go0"));
        crowd(900, "big");
        int pressed = 0;
        for (const bool down : { false, true, false, false }) {
            player.down = down;
            rmp::ui::begin();
            if (rmp::ui::button("go0")) ++pressed;
            rmp::ui::end();
        }
        CHECK(pressed == 1);
    }

    // fills: src/rmp/ui/context.cpp <PassId, MAX_BOUNDS>
    TEST_CASE_FIXTURE(Interface, "more ids in a pass than it asks Clay about") {
        for (int frame = 0; frame < 2; ++frame) {
            rmp::ui::begin();
            rmp::ui::button("First");
            for (int i = 0; i < 700; ++i)
                (void)rmp::ui::detail::element_id("none" + std::to_string(i), {});
            rmp::ui::button("Last");
            rmp::ui::end();
        }
        CHECK(box_of("First").width > 0);
        // It is drawn and takes its place; what is not known is where it was.
        Clay_BoundingBox box{};
        CHECK_FALSE(rmp::ui::detail::bounds_of("Last", 0, 0, &box));
    }

    // fills: src/rmp/ui/context.cpp <uint32_t, MAX_CLIP_DEPTH>
    // fills: src/rmp/ui/context.cpp <Clay_BoundingBox, MAX_CLIP_DEPTH>
    TEST_CASE_FIXTURE(Interface,
                      "scroll areas one inside another, as deep as anybody likes") {
        for (const int deep : { 1, 7, 8, 9, 10, 20, 40 }) {
            CAPTURE(deep);
            rmp::detail::reset_reports_for_tests();
            const int errors = rmp::ui::detail::clay_error_count();
            for (int frame = 0; frame < 3; ++frame) {
                rmp::ui::begin();
                scrolls(deep, [] { rmp::ui::button("Deep"); });
                rmp::ui::button("After");
                rmp::ui::end();
                player.at = middle_of(box_of("Deep"));
            }
            CHECK(rmp::detail::report_count() == (deep > 8 ? 1 : 0));
            CHECK(rmp::ui::wants_pointer());
            CHECK(box_of("After").width > 0);
            CHECK(rmp::ui::detail::clay_error_count() == errors);
            CHECK_FALSE(rmp::ui::detail::frame_open());
        }
    }

    // fills: src/rmp/ui/context.cpp <Blocker, MAX_BLOCKERS>
    TEST_CASE_FIXTURE(Interface, "more open lists than it remembers are in front") {
        const auto frame = [](const int lists) {
            rmp::ui::begin();
            for (int i = 0; i < lists; ++i) {
                rmp::ui::detail::block_pointer(
                    Clay_ElementId{ .id = static_cast<uint32_t>(1000 + i) });
            }
            const bool pressed = rmp::ui::button("Under");
            rmp::ui::end();
            return pressed;
        };
        for (const int lists : { 4, 5, 100 }) {
            CAPTURE(lists);
            for (int i = 0; i < 2; ++i) (void)frame(lists);
            // None of those is anywhere, so the button is still one.
            player.at = middle_of(box_of("Under"));
            bool pressed = frame(lists);
            player.down = true;
            pressed = frame(lists) || pressed;
            player.down = false;
            pressed = frame(lists) || pressed;
            CHECK(pressed);
        }
    }

    TEST_CASE_FIXTURE(
        Interface, "overlays, grids and boxes in the world, as deep as anybody likes") {
        for (const int deep : { 3, 4, 5, 8, 9, 12 }) {
            CAPTURE(deep);
            const int errors = rmp::ui::detail::clay_error_count();
            for (int frame = 0; frame < 3; ++frame) {
                rmp::ui::detail::begin_frame();
                rmp::ui::begin();
                grids(deep, [] { rmp::ui::button("In grids"); });
                boxes(deep, [] { rmp::ui::button("In boxes"); });
                rmp::ui::button("After");
                rmp::ui::end();
                overlays(deep, [] { rmp::ui::button("In overlays"); });
                rmp::ui::begin();
                rmp::ui::button("After them");
                rmp::ui::end();
                rmp::ui::detail::end_frame();
            }
            rmp::ui::detail::begin_frame();
            CHECK(remembered("In grids", 0));
            CHECK(remembered("In boxes", 0));
            CHECK(remembered("After", 0));
            rmp::ui::detail::end_frame();
            CHECK_FALSE(rmp::ui::detail::frame_open());
            CHECK(rmp::ui::detail::clay_error_count() == errors);
        }
    }

    TEST_CASE_FIXTURE(
        Interface, "opened past a limit and closed, the ones around are as they were") {
        // Each of these counts what it could not hold, and the count comes back to none: or the
        // next one closed is somebody else's.
        for (int again = 0; again < 20; ++again) {
            rmp::ui::begin();
            scrolls(15, [] {});
            grids(9, [] {});
            boxes(15, [] {});
            rmp::ui::scroll([] {
                rmp::ui::grid(2, [] {
                    rmp::ui::cell([] { rmp::ui::button("one"); });
                    rmp::ui::cell([] { rmp::ui::button("two"); });
                    rmp::ui::cell([] { rmp::ui::button("three"); });
                });
            });
            rmp::ui::end();
        }
        const Clay_BoundingBox one = box_of("one");
        const Clay_BoundingBox two = box_of("two");
        const Clay_BoundingBox three = box_of("three");
        CHECK(one.y == doctest::Approx(two.y));
        CHECK(two.x > one.x);
        CHECK(three.y > one.y);
        CHECK(three.x == doctest::Approx(one.x));
    }

    TEST_CASE_FIXTURE(Interface,
                      "a control's name of any length is kept in whole letters") {
        for (const std::string_view letter :
             { "a", "\xC3\xB1", "\xE2\x82\xAC", "\xF0\x9F\x98\x80" }) {
            for (int count = 0; count < 60; ++count) {
                std::string name = "x";
                for (int i = 0; i < count; ++i) name += letter;
                CAPTURE(name);
                for (int frame = 0; frame < 2; ++frame) {
                    rmp::ui::begin();
                    rmp::ui::button(name);
                    rmp::ui::focus(name);
                    rmp::ui::end();
                }
                const std::string_view kept = rmp::ui::focused();
                CHECK(name.starts_with(kept));
                CHECK(kept.size() <= 47);
                CHECK((kept.size() - 1) % letter.size() == 0);
                CHECK((kept.size() == name.size() || kept.size() + letter.size() > 47));
            }
        }
    }

    TEST_CASE_FIXTURE(Interface,
                      "past every one of them at once, with somebody playing") {
        std::array<int, 12> chosen{};
        float volume = 0.5f;
        for (int frame = 0; frame < 24; ++frame) {
            CAPTURE(frame);
            player.at = Clay_Vector2{ static_cast<float>((frame * 389) % 4000),
                                      static_cast<float>((frame * 151) % 900) };
            player.down = frame % 2 != 0;
            player.nav.y = (frame % 3) - 1;
            player.nav.x = (frame % 5) - 2 < 0 ? -1 : 1;
            player.nav.activate = frame % 4 == 3;
            player.nav.tab = frame % 7 == 0;
            rmp::ui::detail::begin_frame();
            rmp::ui::begin();
            (void)buttons(0, 60);
            for (std::size_t i = 0; i < chosen.size(); ++i) {
                (void)rmp::ui::dropdown("d" + std::to_string(i), chosen[i],
                                        { "a", "b", "c" });
            }
            (void)rmp::ui::slider("volume", volume, 0, 1);
            rmp::ui::end();
            rmp::ui::begin();
            scrolls(14, [] { (void)buttons(500, 12); });
            grids(9, [] { (void)buttons(600, 12); });
            boxes(14, [] { (void)buttons(700, 12); });
            for (int i = 0; i < 24; ++i) {
                rmp::ui::at(Vector2{ 20.0f * static_cast<float>(i), 50 }, [] {});
                rmp::ui::stack([] { rmp::ui::layer([] {}); });
            }
            rmp::ui::end();
            overlays(frame % 3 == 0 ? 14 : 1, [] { (void)buttons(800, 10); });
            rmp::ui::begin();
            (void)buttons(1000, 70);
            rmp::ui::end();
            rmp::ui::detail::end_frame();
            CHECK_FALSE(rmp::ui::detail::frame_open());
            for (const int one : chosen) CHECK((one >= 0 && one < 3));
            CHECK((volume >= 0 && volume <= 1));
        }
    }
}

TEST_SUITE("limits: world") {
    // fills: include/rmp/behavior.h <Handle<Object>, MAX_SPAWNED>
    TEST_CASE_FIXTURE(Objects,
                      "a spawner with no cap makes more than it remembers, and goes on") {
        World world;
        int made = 0;
        rmp::Object &source = world.spawn();
        const auto &spawner = source.add<rmp::behavior::Spawner>({
            .every_seconds = 0.01f,
            .on_spawn =
                [&made](rmp::Scene &scene, const Vector2 where) {
                    for (int i = 0; i < 7; ++i) scene.spawn({ .position = where });
                    made += 7;
                },
        });
        for (int i = 0; i < 100; ++i) step(world, 0.011f);
        CHECK(made >= 5 * rmp::behavior::MAX_SPAWNED);
        CHECK(spawner.alive() == rmp::behavior::MAX_SPAWNED);
        // The ones it forgot are the game's all the same.
        CHECK(rmp::objects::detail::live_objects(world).size() ==
              static_cast<std::size_t>(made) + 1);
    }

    TEST_CASE_FIXTURE(Objects,
                      "a spawner whose objects die makes room for as many, every time") {
        World world;
        std::vector<rmp::Handle<rmp::Object>> wave;
        rmp::Object &source = world.spawn();
        const auto &spawner = source.add<rmp::behavior::Spawner>({
            .every_seconds = 0.01f,
            .max_alive = rmp::behavior::MAX_SPAWNED,
            .on_spawn =
                [&wave](rmp::Scene &scene, const Vector2 where) {
                    for (int i = 0; i < 9; ++i)
                        wave.push_back(scene.spawn({ .position = where }).handle());
                },
        });
        for (int round = 0; round < 12; ++round) {
            CAPTURE(round);
            wave.clear();
            for (int i = 0; i < 20; ++i) step(world, 0.011f);
            CHECK(spawner.alive() == rmp::behavior::MAX_SPAWNED);
            // Every third one goes, wherever it is in the list.
            int gone = 0;
            for (std::size_t i = 0; i < wave.size(); i += 3) {
                if (!wave[i]) continue;
                wave[i]->destroy();
                ++gone;
            }
            rmp::objects::detail::collect();
            CHECK(spawner.alive() == rmp::behavior::MAX_SPAWNED - gone);
        }
    }

    TEST_CASE_FIXTURE(Objects, "one that runs into more in one step than it has turns") {
        // Each goes slower than the one behind it, so the last one catches them all up, one
        // after another, in the one step.
        for (const int count : { 2, 6, 7, 8, 9, 12, 30 }) {
            CAPTURE(count);
            World world;
            std::vector<rmp::Ref<rmp::Object>> all;
            for (int i = 0; i < count; ++i) {
                rmp::Object &one = world.spawn({
                    .position = { static_cast<float>(i) * 12, 0 },
                    .shape = rmp::rect({ 10, 10 }),
                });
                one.solid = true;
                one.velocity = { static_cast<float>(count - i) * 400, 0 };
                all.emplace_back(one);
            }
            for (int frame = 0; frame < 4; ++frame) {
                step(world, 1.0f);
                for (const rmp::Ref<rmp::Object> &one : all) {
                    REQUIRE(std::isfinite(one->position.x));
                    REQUIRE(std::isfinite(one->position.y));
                }
                // In the order they were in: none went through another.
                for (std::size_t i = 1; i < all.size(); ++i) {
                    CHECK(all[i]->position.x >= all[i - 1]->position.x);
                }
            }
        }
    }

    // fills: src/rmp/scene/collision.cpp <Leg, MOST_TURNS + 1>
    TEST_CASE_FIXTURE(
        Objects,
        "one with no turns left is run into by something that stops for nobody") {
        // As above, and then a wall that moves comes from behind, faster than all of them: who
        // has turned as often as it can in the step is asked to turn once more.
        for (const float speed : { 3000.0f, 6000.0f, 12000.0f, 40000.0f }) {
            CAPTURE(speed);
            World world;
            std::vector<rmp::Ref<rmp::Object>> all;
            for (int i = 0; i < 14; ++i) {
                rmp::Object &one = world.spawn({
                    .position = { static_cast<float>(i) * 12, 0 },
                    .shape = rmp::rect({ 10, 10 }),
                });
                one.solid = true;
                one.velocity = { static_cast<float>(14 - i) * 400, 0 };
                all.emplace_back(one);
            }
            rmp::Object &wall = world.spawn({
                .position = { -speed / 3, 0 },
                .shape = rmp::rect({ 10, 200 }),
            });
            wall.solid = true;
            wall.immovable = true;
            wall.velocity = { speed, 0 };
            for (int frame = 0; frame < 3; ++frame) {
                const float before = wall.position.x;
                step(world, 1.0f);
                CHECK(wall.position.x == doctest::Approx(before + speed));
                for (const rmp::Ref<rmp::Object> &one : all) {
                    REQUIRE(std::isfinite(one->position.x));
                    REQUIRE(std::isfinite(one->position.y));
                }
            }
        }
    }

    TEST_CASE_FIXTURE(Objects, "a crowd of fast solids, every which way, for a while") {
        World world;
        std::vector<rmp::Ref<rmp::Object>> all;
        for (int i = 0; i < 80; ++i) {
            const int row = i / 10;
            rmp::Object &one = world.spawn({
                .position = { static_cast<float>(i % 10) * 14,
                              static_cast<float>(row) * 14 },
                .shape = i % 2 == 0 ? rmp::rect({ 10, 10 }) : rmp::circle(5),
            });
            one.solid = true;
            one.immovable = i % 11 == 0;
            all.emplace_back(one);
        }
        for (int frame = 0; frame < 60; ++frame) {
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto turn =
                    static_cast<float>((i * 37) + static_cast<std::size_t>(frame));
                if (!all[i]->immovable)
                    all[i]->velocity = { std::cos(turn) * 9000, std::sin(turn) * 9000 };
            }
            step(world, 1.0f / 60);
        }
        for (const rmp::Ref<rmp::Object> &one : all) {
            CHECK(std::isfinite(one->position.x));
            CHECK(std::isfinite(one->position.y));
        }
    }
}
