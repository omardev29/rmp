// ---------------------------------------------------------------------------
// Past the limits of src/rmp's own lists, in any combination (tests/limits_test.cpp goes
// past them one at a time): containers of the interface nested in any order and as deep as
// anybody likes, a spawner's waves of any size under any cap while what it made dies, and a
// row of solids that run into one another as often as they can. Nothing stops, what was
// opened is closed, and what comes after is as good as if none of it had been.
// ---------------------------------------------------------------------------

#include "check.h"

#include "../../src/rmp/behavior/behavior_internal.h"
#include "../../src/rmp/internal.h"
#include "../../src/rmp/scene/object_internal.h"
#include "../../src/rmp/scene/scene_internal.h"
#include "../../src/rmp/ui/internal.h"

#include <rmp/behavior.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <doctest.h>
#include <rapidcheck.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace {

struct {
    Clay_Vector2 at{ -1, -1 };
    bool down = false;
} hand;

// NOLINTBEGIN(custom-rmp-raw-pointer): Clay's signature for a measure function
Clay_Dimensions measure_stub(Clay_StringSlice text, Clay_TextElementConfig *config,
                             void * /*user*/) {
    // NOLINTEND(custom-rmp-raw-pointer)
    const float size = config != nullptr ? static_cast<float>(config->fontSize) : 16.0f;
    return Clay_Dimensions{ static_cast<float>(text.length) * size * 0.5f, size };
}

struct Interface {
    Interface() {
        rmp::scenes::detail::shutdown();
        hand.at = Clay_Vector2{ -1, -1 };
        hand.down = false;
        rmp::ui::detail::set_measure_provider(measure_stub);
        rmp::ui::detail::set_pointer_provider([](Clay_Vector2 &at, bool &down) {
            at = hand.at;
            down = hand.down;
        });
        rmp::ui::detail::set_nav_provider(
            [](rmp::ui::detail::NavState &out) { out = {}; });
        rmp::ui::detail::set_test_viewport(1280, 720);
    }
    Interface(const Interface &) = delete;
    Interface &operator=(const Interface &) = delete;
    ~Interface() {
        rmp::ui::shutdown();
        rmp::ui::detail::set_measure_provider(rmp::ui::detail::measure_with_raylib);
        rmp::ui::detail::set_pointer_provider(rmp::ui::detail::pointer_from_raylib);
        rmp::ui::detail::set_nav_provider(rmp::ui::detail::nav_from_raylib);
        rmp::ui::detail::set_test_viewport(0, 0);
        rmp::detail::reset_reports_for_tests();
    }
};

// Each kind of container inside the one before, and a button in the last.
void nest(const std::span<const int> kinds, const std::string &name) {
    if (kinds.empty()) {
        rmp::ui::button(name);
        return;
    }
    const auto inside = [&] { nest(kinds.subspan(1), name); };
    switch (kinds.front()) {
        case 0:
            rmp::ui::scroll(inside);
            break;
        case 1:
            rmp::ui::grid(2, [&] { rmp::ui::cell(inside); });
            break;
        case 2:
            rmp::ui::at(Vector2{ 300, 300 }, inside);
            break;
        case 3:
            rmp::ui::overlay(inside);
            break;
        case 4:
            rmp::ui::row(inside);
            break;
        default:
            rmp::ui::panel(inside);
            break;
    }
}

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
        rmp::detail::reset_reports_for_tests();
    }
};

void step(const rmp::Scene &scene, const float seconds) {
    rmp::objects::detail::update(scene, seconds);
    rmp::objects::detail::collide(scene);
    rmp::objects::detail::collect();
}

} // namespace

TEST_SUITE("limits: properties") {
    TEST_CASE("containers in any order and as deep as anybody likes") {
        rmp::test::check("nested past every limit, and closed", [] {
            const Interface interface;
            using Nest = std::vector<int>;
            const auto nests = *rc::gen::resize(
                4,
                rc::gen::container<std::vector<Nest>>(rc::gen::resize(
                    20, rc::gen::container<Nest>(rc::gen::inRange(0, 6)))));
            const int errors = rmp::ui::detail::clay_error_count();
            const int frames = *rc::gen::inRange(1, 4);
            for (int frame = 0; frame < frames; ++frame) {
                hand.at = Clay_Vector2{ static_cast<float>(*rc::gen::inRange(-10, 1300)),
                                        static_cast<float>(*rc::gen::inRange(-10, 740)) };
                hand.down = *rc::gen::arbitrary<bool>();
                rmp::ui::begin();
                for (std::size_t i = 0; i < nests.size(); ++i)
                    nest(nests[i], "n" + std::to_string(i));
                rmp::ui::end();
                RC_ASSERT(!rmp::ui::detail::frame_open());
            }
            for (int frame = 0; frame < 2; ++frame) {
                rmp::ui::begin();
                rmp::ui::grid(2, [] {
                    rmp::ui::cell([] { rmp::ui::button("left"); });
                    rmp::ui::cell([] { rmp::ui::button("right"); });
                    rmp::ui::cell([] { rmp::ui::button("below"); });
                });
                rmp::ui::end();
            }
            Clay_BoundingBox left{};
            Clay_BoundingBox right{};
            Clay_BoundingBox below{};
            RC_ASSERT(rmp::ui::detail::bounds_of("left", 0, 0, &left));
            RC_ASSERT(rmp::ui::detail::bounds_of("right", 0, 0, &right));
            RC_ASSERT(rmp::ui::detail::bounds_of("below", 0, 0, &below));
            RC_ASSERT(right.x > left.x);
            RC_ASSERT(below.y > left.y);
            RC_ASSERT(std::fabs(right.y - left.y) < 1);
            RC_ASSERT(std::fabs(below.x - left.x) < 1);
            RC_ASSERT(rmp::ui::detail::clay_error_count() == errors);
        });
    }

    TEST_CASE("waves of any size, under any cap, while what they made dies") {
        rmp::test::check("a spawner past what it remembers", [] {
            const Objects objects;
            World world;
            const int cap = *rc::gen::inRange(-2, 100);
            std::vector<rmp::Handle<rmp::Object>> made;
            int wave = 0;
            rmp::Object &source = world.spawn();
            const auto &spawner = source.add<rmp::behavior::Spawner>({
                .every_seconds = 0.01f,
                .max_alive = cap,
                .on_spawn =
                    [&](rmp::Scene &scene, const Vector2 where) {
                        for (int i = 0; i < wave; ++i)
                            made.push_back(scene.spawn({ .position = where }).handle());
                    },
            });
            const int frames = *rc::gen::inRange(1, 25);
            for (int frame = 0; frame < frames; ++frame) {
                wave = *rc::gen::inRange(0, 90);
                step(world, 0.011f);
                const int every = *rc::gen::inRange(1, 8);
                for (std::size_t i = 0; i < made.size(); ++i) {
                    if (made[i] && i % static_cast<std::size_t>(every) == 1)
                        made[i]->destroy();
                }
                rmp::objects::detail::collect();
                const auto living =
                    std::ranges::count_if(made, [](const rmp::Handle<rmp::Object> &one) {
                        return static_cast<bool>(one);
                    });
                RC_ASSERT(spawner.alive() >= 0);
                RC_ASSERT(spawner.alive() <= living);
                RC_ASSERT(spawner.alive() <= rmp::behavior::MAX_SPAWNED);
                if (cap > 0) RC_ASSERT(spawner.alive() <= cap);
            }
        });
    }

    TEST_CASE("a row of solids that run into one another as often as they can") {
        rmp::test::check("more turns in a step than one has", [] {
            const Objects objects;
            World world;
            std::vector<rmp::Ref<rmp::Object>> all;
            const int count = *rc::gen::inRange(2, 24);
            for (int i = 0; i < count; ++i) {
                rmp::Object &one = world.spawn({
                    .position = { static_cast<float>(i) * 12, 0 },
                    .shape = rmp::rect({ 10, 10 }),
                });
                one.solid = true;
                one.velocity = { static_cast<float>(*rc::gen::inRange(-9000, 9000)), 0 };
                all.emplace_back(one);
            }
            for (int frame = 0; frame < 3; ++frame) {
                step(world, 1.0f);
                for (const rmp::Ref<rmp::Object> &one : all) {
                    RC_ASSERT(std::isfinite(one->position.x));
                    RC_ASSERT(std::isfinite(one->position.y));
                }
            }
        });
    }
}
