// ===========================================================================
// What one system of the framework does to another. Each has its own tests, and
// each was right on its own when these went wrong: a Chase with a Pathfind, a
// Platformer with an Animator, an Area paused from its own on_enter, a press that
// ends in another scene. So the cases here put two or three of them together, and
// the ones at the end ask of every behavior of the catalogue what has to be so
// whatever it does: a frame of no time changes nothing, and what was paused goes
// on from where it was.
//
// No window: input through the fake devices, and time a number the test passes.
// ===========================================================================

#include <doctest.h>

#include "../src/rmp/behavior/behavior_internal.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/tilemap/tilemap_internal.h"

#include <rmp/assets.h>
#include <rmp/behavior.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/tilemap.h>

#include <algorithm>
<<<<<<< HEAD
=======
#include <array>
>>>>>>> ccr-efc98317-t8ebp2-cd
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

<<<<<<< HEAD
using namespace rmp::behavior;
=======
using rmp::behavior::Animator;
using rmp::behavior::Area;
using rmp::behavior::Ball;
using rmp::behavior::Chase;
using rmp::behavior::Collectible;
using rmp::behavior::Draggable;
using rmp::behavior::Face;
using rmp::behavior::Health;
using rmp::behavior::Hitbox;
using rmp::behavior::kinds;
using rmp::behavior::Orbit;
using rmp::behavior::Pathfind;
using rmp::behavior::Patrol;
using rmp::behavior::Platformer;
using rmp::behavior::Runner;
using rmp::behavior::Shooter;
using rmp::behavior::StateMachine;
using rmp::behavior::TopDown;
>>>>>>> ccr-efc98317-t8ebp2-cd
namespace objects = rmp::objects::detail;
namespace scenes = rmp::scenes::detail;

class World : public rmp::Scene {
public:
    ~World() override { objects::release_scene(*this); }
};

struct {
    rmp::input::detail::DeviceState devices;
} fake;

void fake_sample(rmp::input::detail::DeviceState &out) { out = fake.devices; }

struct Fixture {
    Fixture() { clean(); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
    Fixture(Fixture &&) = delete;
    Fixture &operator=(Fixture &&) = delete;
    ~Fixture() {
        scenes::shutdown();
        clean();
        rmp::input::detail::reset();
        rmp::detail::release_all();
    }

private:
    static void clean() {
        objects::reset_for_tests();
        objects::reset_behaviors_for_tests();
        objects::reset_pointer_for_tests();
        rmp::input::detail::reset();
        fake.devices = rmp::input::detail::DeviceState{};
        rmp::input::detail::set_sample_provider(fake_sample);
        rmp::detail::reset_reports_for_tests();
    }
};

constexpr float STEP = 1.0f / 64;

void frame(const rmp::Scene &scene, float delta = STEP) {
    rmp::input::detail::begin_frame();
    objects::update(scene, delta);
    objects::collide(scene);
    objects::collect();
}

void frames(const rmp::Scene &scene, int count, float delta = STEP) {
    for (int i = 0; i < count; ++i) frame(scene, delta);
}

rmp::Object &box(rmp::Scene &scene, Vector2 at, Vector2 size) {
    return scene.spawn({ .position = at, .shape = rmp::rect(size) });
}

// A solid nobody moves.
rmp::Object &wall(rmp::Scene &scene, Vector2 at, Vector2 size) {
    rmp::Object &made = box(scene, at, size);
    made.solid = true;
    made.immovable = true;
    return made;
}

// A sheet with a tag of `pictures` pictures of an eighth of a second for each name.
rmp::SpriteSheet sheet_with(const std::vector<std::string> &names, int pictures = 1) {
    rmp::SheetData data{};
    data.width = 16;
    data.height = 16;
    for (const std::string &name : names) {
        const int first = static_cast<int>(data.frames.size());
        for (int i = 0; i < pictures; ++i) {
            data.frames.push_back(
                { .source = { static_cast<float>((first + i) * 16), 0, 16, 16 },
                  .seconds = 0.125f });
        }
<<<<<<< HEAD
        data.tags.push_back(
            { .name = name, .from = first, .to = first + pictures - 1 });
=======
        data.tags.push_back({ .name = name, .from = first, .to = first + pictures - 1 });
>>>>>>> ccr-efc98317-t8ebp2-cd
    }
    return rmp::SpriteSheet{ rmp::detail::adopt(rmp::detail::ResourceKind::SHEET,
                                                std::move(data)) };
}

// A map of cells of 16: '#' is solid.
void give_map(rmp::Tilemap &map, const std::vector<std::string> &rows) {
<<<<<<< HEAD
    std::string text = R"({"width":)" + std::to_string(rows[0].size()) +
        R"(,"height":)" + std::to_string(rows.size()) +
=======
    std::string text = R"({"width":)" + std::to_string(rows[0].size()) + R"(,"height":)" +
        std::to_string(rows.size()) +
>>>>>>> ccr-efc98317-t8ebp2-cd
        R"(,"tilewidth":16,"tileheight":16,"orientation":"orthogonal",)"
        R"("renderorder":"right-down","infinite":false,"type":"map","version":"1.10",)"
        R"("tiledversion":"1.11.0","nextlayerid":2,"nextobjectid":1,)"
        R"("tilesets":[{"firstgid":1,"name":"t","tilewidth":16,"tileheight":16,)"
        R"("tilecount":1,"columns":1,"image":"t.png","imagewidth":16,"imageheight":16,)"
        R"("margin":0,"spacing":0}],"layers":[{"id":1,"class":"solid","name":"solid","type":"tilelayer",)"
        R"("visible":true,"opacity":1,"x":0,"y":0,"width":)" +
        std::to_string(rows[0].size()) + R"(,"height":)" + std::to_string(rows.size()) +
        R"(,"data":[)";
    bool first = true;
    for (const std::string &row : rows) {
        for (const char c : row) {
            if (!first) text += ',';
            first = false;
            text += c == '#' ? '1' : '0';
        }
    }
    text += "]}]}";
    rmp::tilemap::detail::Access::adopt(
        map,
        rmp::tilemap::detail::parse_map(text.data(), static_cast<int>(text.size()),
                                        "test.json", ""));
    REQUIRE(map.valid());
    for (std::size_t y = 0; y < rows.size(); ++y) {
        for (std::size_t x = 0; x < rows[y].size(); ++x) {
            REQUIRE(map.solid_at({ static_cast<float>(x) * 16 + 8,
                                   static_cast<float>(y) * 16 + 8 }) ==
                    (rows[y][x] == '#'));
        }
    }
}

// The pointer over a scene of the stack, as a player moves it: the scene stack
// drives the frame, so what is pressed goes where it would in a game.
struct Hand {
<<<<<<< HEAD
    void at(Vector2 where, bool down, bool pressed_again = false) const {
        rmp::Scene &scene = rmp::Scene::current();
=======
    static void at(Vector2 where, bool down, bool pressed_again = false) {
        const rmp::Scene &scene = rmp::Scene::current();
>>>>>>> ccr-efc98317-t8ebp2-cd
        fake.devices.pointer = scene.camera.to_screen(where);
        fake.devices.mouse[0] = down;
        fake.devices.clicks[0] = pressed_again ? 1 : 0;
        rmp::input::detail::begin_frame();
        scenes::update(STEP);
        scenes::apply_pending();
    }
};

} // namespace

// ---------------------------------------------------------------------------
// Chase and Pathfind
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "together: a Chase stops as far off with a Pathfind") {
    // Alone, with the Pathfind added after it and before it; from every side.
    for (const float stop : { 0.0f, 10.0f, 25.0f }) {
        for (const int order : { 0, 1, 2 }) {
<<<<<<< HEAD
            for (const Vector2 from :
                 { Vector2{ 40, 0 }, Vector2{ -40, 0 }, Vector2{ 0, 40 },
                   Vector2{ 30, -30 } }) {
=======
            for (const Vector2 from : { Vector2{ 40, 0 }, Vector2{ -40, 0 },
                                        Vector2{ 0, 40 }, Vector2{ 30, -30 } }) {
>>>>>>> ccr-efc98317-t8ebp2-cd
                CAPTURE(stop);
                CAPTURE(order);
                CAPTURE(from.x);
                CAPTURE(from.y);
                World world;
<<<<<<< HEAD
                rmp::Object &player = world.spawn({ .position = from });
                rmp::Object &guard = world.spawn();
                if (order == 1) guard.add<Pathfind>();
                guard.add<Chase>({ .target = player.handle<>(),
                                   .speed = 600,
                                   .stop_distance = stop });
=======
                const rmp::Object &player = world.spawn({ .position = from });
                rmp::Object &guard = world.spawn();
                if (order == 1) guard.add<Pathfind>();
                guard.add<Chase>(
                    { .target = player.handle<>(), .speed = 600, .stop_distance = stop });
>>>>>>> ccr-efc98317-t8ebp2-cd
                if (order == 2) guard.add<Pathfind>();
                float nearest = 1000;
                for (int i = 0; i < 60; ++i) {
                    frame(world, 1.0f / 30);
<<<<<<< HEAD
                    nearest = std::min(nearest,
                                       std::hypot(from.x - guard.position.x,
                                                  from.y - guard.position.y));
=======
                    nearest = std::min(
                        nearest,
                        std::hypot(from.x - guard.position.x, from.y - guard.position.y));
>>>>>>> ccr-efc98317-t8ebp2-cd
                }
                CHECK(nearest == doctest::Approx(stop).epsilon(0.02));
                CHECK(std::hypot(guard.velocity.x, guard.velocity.y) < 0.01f);
            }
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: a Pathfind goes the whole way once nobody steers") {
    World world;
<<<<<<< HEAD
    rmp::Object &player = world.spawn({ .position = { 40, 0 } });
    rmp::Object &guard = world.spawn();
    guard.add<Pathfind>({ .speed = 600 });
    guard.add<Chase>(
        { .target = player.handle<>(), .speed = 600, .stop_distance = 10 });
=======
    const rmp::Object &player = world.spawn({ .position = { 40, 0 } });
    rmp::Object &guard = world.spawn();
    guard.add<Pathfind>({ .speed = 600 });
    guard.add<Chase>({ .target = player.handle<>(), .speed = 600, .stop_distance = 10 });
>>>>>>> ccr-efc98317-t8ebp2-cd
    frames(world, 60, 1.0f / 30);
    CHECK(guard.position.x == doctest::Approx(30).epsilon(0.02));
    guard.remove<Chase>();
    guard.get<Pathfind>()->goal = Vector2{ 100, 0 };
    guard.get<Pathfind>()->target = {};
    frames(world, 60, 1.0f / 30);
    CHECK(guard.position.x == doctest::Approx(100).epsilon(0.001));
    CHECK(guard.get<Pathfind>()->arrived());
}

TEST_CASE_FIXTURE(Fixture, "together: a Pathfind arrives beside who stands on its goal") {
    for (const float width : { 0.0f, 2.0f, 8.0f, 16.0f, 40.0f }) {
        for (const bool round : { false, true }) {
            CAPTURE(width);
            CAPTURE(round);
            World world;
            const auto body = [&] {
                return round ? rmp::circle(width / 2) : rmp::rect({ width, width });
            };
            rmp::Object &walker = world.spawn();
            walker.solid = true;
            walker.collider = body();
            walker.add<Pathfind>({ .goal = Vector2{ 64, 0 }, .speed = 64 });
            rmp::Object &there = world.spawn({ .position = { 64, 0 } });
            there.collider = body();
            there.solid = true;
            there.immovable = true;
            frames(world, 128);
            CHECK(walker.get<Pathfind>()->arrived());
            CHECK(walker.position.x == doctest::Approx(64 - width).epsilon(0.001));
            CHECK(walker.velocity.x == 0);
            const Vector2 rests = walker.position;
            frames(world, 200);
            CHECK(walker.position.x == rests.x);
            // Whoever stood there goes, and the way is free.
            there.destroy();
            frames(world, 128);
            CHECK(walker.position.x == doctest::Approx(64).epsilon(0.001));
            CHECK(walker.get<Pathfind>()->arrived());
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: what is in the way of a goal is not on it") {
    World world;
    rmp::Object &walker = box(world, { 0, 0 }, { 8, 8 });
    walker.solid = true;
    walker.add<Pathfind>({ .goal = Vector2{ 64, 0 }, .speed = 64 });
    rmp::Object &door = wall(world, { 32, 0 }, { 8, 8 });
    frames(world, 200);
    CHECK_FALSE(walker.get<Pathfind>()->arrived());
    CHECK(walker.position.x == doctest::Approx(24));
    // Nor is one on the goal that it walks through, or that is not solid.
    door.collision_layer = 0;
    door.collision_mask = 0;
    door.position.x = 64;
    frames(world, 200);
    CHECK(walker.position.x == doctest::Approx(64));
    CHECK(walker.get<Pathfind>()->arrived());
}

<<<<<<< HEAD
TEST_CASE_FIXTURE(Fixture, "together: a monster that reaches the player goes on hurting") {
=======
TEST_CASE_FIXTURE(Fixture,
                  "together: a monster that reaches the player goes on hurting") {
>>>>>>> ccr-efc98317-t8ebp2-cd
    // It is there, and says so; and it goes on against the player, or nothing would
    // touch and its Hitbox would hit once and never again.
    for (const bool pathfind : { false, true }) {
        CAPTURE(pathfind);
        World world;
        rmp::Object &player = wall(world, { 64, 0 }, { 16, 16 });
        player.add<Health>(
            { .hp = 100, .invulnerable_for = 0.25f, .destroy_on_death = false });
        rmp::Object &monster = box(world, { 0, 0 }, { 16, 16 });
        monster.solid = true;
        monster.add<Hitbox>({ .damage = 1 });
        monster.add<Chase>({ .target = player.handle<>(), .speed = 64 });
        if (pathfind) monster.add<Pathfind>();
        frames(world, 64);
        const int early = player.get<Health>()->hp;
        CHECK(early < 100);
        if (pathfind) CHECK(monster.get<Pathfind>()->arrived());
        frames(world, 128);
        CHECK(player.get<Health>()->hp <= early - 6);
        CHECK(monster.position.x == doctest::Approx(48).epsilon(0.01));
    }
}

// ---------------------------------------------------------------------------
// Patrol
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "together: a Patrol is as fast as it says at any frame rate") {
    for (const float apart : { 0.125f, 1.0f, 3.0f, 40.0f }) {
        for (const float speed : { 8.0f, 100.0f }) {
            for (const int hz : { 30, 32, 60, 64, 144 }) {
                CAPTURE(apart);
                CAPTURE(speed);
                CAPTURE(hz);
                World world;
                rmp::Object &guard = world.spawn();
<<<<<<< HEAD
                Patrol &patrol = guard.add<Patrol>({ .speed = speed });
=======
                auto &patrol = guard.add<Patrol>({ .speed = speed });
>>>>>>> ccr-efc98317-t8ebp2-cd
                for (int i = 1; i <= 2000; ++i)
                    patrol.waypoints.push_back({ static_cast<float>(i) * apart, 0 });
                frames(world, hz, 1.0f / static_cast<float>(hz));
                CHECK(guard.position.x == doctest::Approx(speed).epsilon(0.01));
                // Of the point after the ones it has been to: the first is 1 * apart.
                CHECK(std::abs(static_cast<float>(patrol.heading_for()) -
                               std::floor(speed / apart)) <= 1);
            }
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: a path shorter than a frame's way has an end") {
    for (const bool ping_pong : { false, true }) {
        World world;
        rmp::Object &guard = world.spawn();
        guard.add<Patrol>({ .waypoints = { { 0, 0 }, { 1, 0 }, { 1, 1 } },
                            .speed = 100000,
                            .ping_pong = ping_pong });
        frames(world, 20);
        CHECK(guard.position.x >= -0.01f);
        CHECK(guard.position.x <= 1.01f);
        CHECK(guard.position.y <= 1.01f);
        // All in one place, and none of no time.
        guard.get<Patrol>()->waypoints = { { 5, 5 }, { 5, 5 } };
        frames(world, 5);
        frame(world, 0);
        CHECK(guard.position.x == 5);
        CHECK(guard.position.y == 5);
    }
}

<<<<<<< HEAD
TEST_CASE_FIXTURE(Fixture, "together: a guard stays on its platform however long a frame") {
=======
TEST_CASE_FIXTURE(Fixture,
                  "together: a guard stays on its platform however long a frame") {
>>>>>>> ccr-efc98317-t8ebp2-cd
    const std::vector<std::string> ledge{
        "............", "............", "............",
        "............", "..######....", "............",
    };
    for (const float speed : { 60.0f, 256.0f, 1000.0f, 5000.0f }) {
        for (const int steps : { 1, 2, 4, 16 }) {
            for (const bool left : { false, true }) {
                for (const bool guarded : { true, false }) {
                    CAPTURE(speed);
                    CAPTURE(steps);
                    CAPTURE(left);
                    CAPTURE(guarded);
                    World world;
                    give_map(world.map, ledge);
                    world.gravity = { 0, 900 };
                    rmp::Object &guard =
                        box(world, { left ? 50.0f : 110.0f, 60 }, { 8, 8 });
                    guard.solid = true;
                    guard.gravity_scale = 1;
                    guard.flip_x = left;
                    guard.add<Patrol>({ .speed = speed, .turn_at_ledges = guarded });
                    frames(world, 64 * steps, 3.0f / (64.0f * static_cast<float>(steps)));
                    if (guarded) {
                        CHECK(guard.position.y == doctest::Approx(60).epsilon(0.01));
                        CHECK(guard.position.x > 32 - 5);
                        CHECK(guard.position.x < 128 + 5);
                    } else {
                        CHECK(guard.position.y > 80);
                    }
                }
            }
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: a gap narrower than a step is a drop too") {
    for (const int steps : { 1, 8 }) {
        CAPTURE(steps);
        World world;
        give_map(world.map, { "............", "............", "####.#######" });
        world.gravity = { 0, 900 };
        rmp::Object &guard = box(world, { 24, 28 }, { 8, 8 });
        guard.solid = true;
        guard.gravity_scale = 1;
        guard.add<Patrol>({ .speed = 700 });
        float furthest = 0;
        for (int i = 0; i < 40 * steps; ++i) {
            frame(world, 0.05f / static_cast<float>(steps));
            furthest = std::max(furthest, guard.position.x);
        }
        CHECK(furthest < 64 + 5);
        CHECK(guard.position.y == doctest::Approx(28).epsilon(0.01));
    }
}

TEST_CASE_FIXTURE(Fixture, "together: a guard something stops still turns round") {
    // What the map does not know: another solid object. With frames of no time
    // before and after it is stopped, too.
    for (const int idle : { 0, 1, 3 }) {
        CAPTURE(idle);
        World world;
        wall(world, { 40, 0 }, { 8, 40 });
        wall(world, { -40, 0 }, { 8, 40 });
        rmp::Object &guard = box(world, { 0, 0 }, { 8, 8 });
        guard.solid = true;
        guard.add<Patrol>({ .speed = 64 });
        int turns = 0;
        bool facing = guard.flip_x;
        for (int i = 0; i < 400; ++i) {
            for (int k = 0; k < idle; ++k) frame(world, 0);
            frame(world);
            if (guard.flip_x != facing) ++turns;
            facing = guard.flip_x;
        }
        CHECK(turns >= 5);
        CHECK(turns <= 7);
    }
}

// ---------------------------------------------------------------------------
// The ground: Platformer and Runner, solid objects, masks and shapes
// ---------------------------------------------------------------------------

namespace {

struct Ground {
    Vector2 at;
    rmp::Shape top;
    rmp::Shape feet;
    unsigned mask = 0xFFFFFFFFu; // the player's
    unsigned floor_mask = 0xFFFFFFFFu;
    bool solid = true;
    bool stands = true;
};

template <class B> bool can_jump(const Ground &on) {
    World world;
    rmp::Object &floor = world.spawn({ .position = { 40, 48 } });
    floor.collider = on.top;
    floor.solid = on.solid;
    floor.immovable = true;
    floor.collision_layer = 2;
    floor.collision_mask = on.floor_mask;
    rmp::Object &player = world.spawn({ .position = on.at });
    player.collider = on.feet;
    player.collision_mask = on.mask;
    if constexpr (std::is_same_v<B, Runner>) {
        player.add<Runner>({ .speed = 0, .accelerate = 0 });
    } else {
        player.add<B>();
    }
    fake.devices.keys[KEY_SPACE] = false;
    rmp::input::action("ui_accept", KEY_SPACE);
    frames(world, 32);
    fake.devices.keys[KEY_SPACE] = true;
    frame(world);
    fake.devices.keys[KEY_SPACE] = false;
    return player.velocity.y < 0;
}

} // namespace

TEST_CASE_FIXTURE(Fixture, "together: whoever is held up can jump, and nobody else") {
    const rmp::Shape plank = rmp::rect({ 16, 8 });
    const rmp::Shape body = rmp::rect({ 8, 8 });
    const rmp::Shape ball = rmp::circle(4);
    const std::vector<Ground> rows{
        { .at = { 40, 40 }, .top = plank, .feet = body },
        // Two units of the feet on it, on either side; and none of them.
        { .at = { 50, 40 }, .top = plank, .feet = body },
        { .at = { 30, 40 }, .top = plank, .feet = body },
        { .at = { 53, 40 }, .top = plank, .feet = body, .stands = false },
        // Either one's mask makes the two meet; with neither they do not.
        { .at = { 40, 40 }, .top = plank, .feet = body, .mask = 2, .floor_mask = 0 },
        { .at = { 50, 40 }, .top = plank, .feet = body, .mask = 2, .floor_mask = 0 },
        { .at = { 40, 40 }, .top = plank, .feet = body, .mask = 4, .floor_mask = 1 },
        { .at = { 50, 40 }, .top = plank, .feet = body, .mask = 4, .floor_mask = 1 },
        { .at = { 40, 40 },
          .top = plank,
          .feet = body,
          .mask = 4,
          .floor_mask = 4,
          .stands = false },
        { .at = { 50, 40 }, .top = plank, .feet = body, .solid = false, .stands = false },
        // Beside it, edge to edge: a wall is no floor.
        { .at = { 52, 48 }, .top = plank, .feet = body, .stands = false },
        // Round feet on a flat top, and flat ones on a round one.
        { .at = { 40, 40 }, .top = plank, .feet = ball },
        { .at = { 47, 40 }, .top = plank, .feet = ball },
        { .at = { 40, 36 }, .top = rmp::circle(8), .feet = body },
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        CAPTURE(i);
        CHECK(can_jump<Platformer>(rows[i]) == rows[i].stands);
        CHECK(can_jump<Runner>(rows[i]) == rows[i].stands);
    }
}

// ---------------------------------------------------------------------------
// The Animator, and who else moves the object
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "together: jump and fall, whoever brings the gravity") {
    for (const int kind : { 0, 1, 2 }) {
        for (const bool first : { false, true }) { // the Animator before the walk
            CAPTURE(kind);
            CAPTURE(first);
            World world;
            world.gravity = { 0, 2000 };
            wall(world, { 0, 60 }, { 400, 8 });
            rmp::Object &hero = box(world, { 0, -50 }, { 8, 8 });
            hero.solid = true;
            hero.sprite.sheet = sheet_with({ "idle", "run", "jump", "fall" });
            hero.gravity_scale = 1;
            if (first) hero.add<Animator>();
            if (kind == 1) hero.add<Platformer>();
            if (kind == 2) hero.add<Runner>({ .speed = 0, .accelerate = 0 });
            if (!first) hero.add<Animator>();
            hero.velocity.y = -200;
            frame(world);
            CHECK(hero.get<Animator>()->playing() == "jump");
            frames(world, 15);
            CHECK(hero.get<Animator>()->playing() == "fall");
            CHECK(hero.sprite.playing() == "fall");
            // On the floor a body with the scene's gravity has a frame's worth of it
            // for a speed, 31 here: less than what it is told to call moving.
            hero.get<Animator>()->moving_at = 40;
            frames(world, 64);
            CHECK(hero.get<Animator>()->playing() == "idle");
        }
    }
    // Nobody falls who walks up the screen with no gravity; nor by a Platformer
    // that is paused.
    World world;
    rmp::Object &hero = box(world, { 0, 0 }, { 8, 8 });
    hero.sprite.sheet = sheet_with({ "idle", "run", "jump", "fall" });
    hero.add<Animator>();
    hero.velocity = { 0, -50 };
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "run");
    hero.add<Platformer>();
    hero.enable<Platformer>(false);
    hero.velocity = { 0, 50 };
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "run");
}

TEST_CASE_FIXTURE(Fixture, "together: the death ends, whatever played it before") {
    for (const int mode : { 0, 1, 2 }) {
        for (const bool other_sheet : { false, true }) {
            CAPTURE(mode);
            CAPTURE(other_sheet);
            World world;
            rmp::Object &hero = world.spawn();
            hero.sprite.sheet = sheet_with({ "idle", "die" }, 2);
            hero.add<Health>({ .hp = 1, .destroy_on_death = false });
            hero.add<Animator>();
            if (mode != 0) {
                hero.get<Animator>()->rules.push_back(
                    { .tag = "die", .when = [](rmp::Object &) { return true; } });
            }
            frame(world, 1.0f / 32);
            hero.get<Animator>()->rules.clear();
            if (mode == 2) frame(world, 1.0f / 32);
            if (other_sheet) hero.sprite.sheet = sheet_with({ "idle", "die" }, 2);
            REQUIRE(hero.get<Health>()->damage(hero, 1));
            int back = 0;
            for (int i = 0; i < 32; ++i) {
                const int was = hero.sprite.frame_index();
                frame(world, 1.0f / 32);
                if (i > 0 && hero.sprite.frame_index() < was) ++back;
            }
            CHECK(back == 0);
            CHECK(hero.sprite.finished());
            CHECK(hero.sprite.frame_index() == 3);
            // Alive again, it goes back to what it does alive.
            hero.get<Health>()->hp = 1;
            frame(world, 1.0f / 32);
            CHECK(hero.sprite.playing() == "idle");
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: one tag for standing and for the death") {
    World world;
    rmp::Object &hero = world.spawn();
    hero.sprite.sheet = sheet_with({ "still" }, 2);
    hero.add<Health>({ .hp = 1, .destroy_on_death = false });
    hero.add<Animator>({ .idle = "still", .die = "still" });
    frames(world, 64, 1.0f / 32);
    CHECK_FALSE(hero.sprite.finished()); // alive, it goes round
    REQUIRE(hero.get<Health>()->damage(hero, 1));
    frames(world, 64, 1.0f / 32);
    CHECK(hero.sprite.finished());
    hero.get<Health>()->hp = 1;
    frames(world, 64, 1.0f / 32);
    CHECK_FALSE(hero.sprite.finished());
}

// ---------------------------------------------------------------------------
// The sprite: another sheet, a part of one, and the clock
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "together: another sheet plays nothing until it is asked") {
    rmp::SheetData data{};
    data.width = data.height = 16;
    for (int i = 0; i < 4; ++i)
<<<<<<< HEAD
        data.frames.push_back({ .source = { static_cast<float>(i * 16), 0, 16, 16 },
                                .seconds = 0.125f });
=======
        data.frames.push_back(
            { .source = { static_cast<float>(i * 16), 0, 16, 16 }, .seconds = 0.125f });
>>>>>>> ccr-efc98317-t8ebp2-cd
    data.tags.push_back({ .name = "attack", .from = 2, .to = 3 });
    const rmp::SpriteSheet b{ rmp::detail::adopt(rmp::detail::ResourceKind::SHEET,
                                                 std::move(data)) };
    World world;
    rmp::Object &hero = world.spawn();
    hero.sprite.sheet = sheet_with({ "idle" }, 2);
    hero.sprite.play("idle");
    frames(world, 10, 1.0f / 32);
    const rmp::SpriteSheet a = hero.sprite.sheet;
    hero.sprite.sheet = b;
    const int shown = hero.sprite.frame_index();
    for (int i = 0; i < 64; ++i) {
        frame(world, 1.0f / 32);
        CHECK(hero.sprite.playing().empty());
        CHECK(hero.sprite.frame_index() == shown);
    }
    hero.sprite.play("attack");
    CHECK(hero.sprite.frame_index() == 2);
    frames(world, 5, 1.0f / 32);
    CHECK(hero.sprite.frame_index() == 3);
    // Back on the first, what plays there is what was asked of the other: nothing.
    hero.sprite.sheet = a;
    CHECK(hero.sprite.playing().empty());
}

TEST_CASE_FIXTURE(Fixture, "together: a tag lasts as long forwards as backwards") {
    for (const int fps : { 24, 30, 32, 48, 50, 60, 120, 144, 240 }) {
        for (const bool backwards : { false, true }) {
            CAPTURE(fps);
            CAPTURE(backwards);
            rmp::SheetData data{};
            for (int i = 0; i < 4; ++i) // 0.125, 0.25, 0.375, 0.5: 1.25 s
<<<<<<< HEAD
                data.frames.push_back(
                    { .seconds = 0.125f * static_cast<float>(i + 1) });
=======
                data.frames.push_back({ .seconds = 0.125f * static_cast<float>(i + 1) });
>>>>>>> ccr-efc98317-t8ebp2-cd
            data.tags.push_back(
                { .name = "walk", .from = 0, .to = 3, .reverse = backwards });
            World world;
            rmp::Object &hero = world.spawn();
            hero.sprite.sheet = rmp::SpriteSheet{ rmp::detail::adopt(
                rmp::detail::ResourceKind::SHEET, std::move(data)) };
            hero.sprite.play("walk", false);
            const int due = (fps * 5 + 3) / 4;
            frames(world, due - 1, 1.0f / static_cast<float>(fps));
            CHECK_FALSE(hero.sprite.finished());
            frame(world, 1.0f / static_cast<float>(fps));
            CHECK(hero.sprite.finished());
        }
    }
}

<<<<<<< HEAD
TEST_CASE_FIXTURE(Fixture, "together: a part of a sheet is what is shown and what it is") {
=======
TEST_CASE_FIXTURE(Fixture,
                  "together: a part of a sheet is what is shown and what it is") {
>>>>>>> ccr-efc98317-t8ebp2-cd
    World world;
    rmp::Object &hero = world.spawn({ .position = { 100, 100 } });
    hero.sprite.sheet = sheet_with({ "idle" }, 2);
    hero.sprite.set_frame(1);
    CHECK(objects::sprite_source(hero.sprite).x == 16);
    CHECK(hero.world_bounds().width == 16);
    hero.sprite.source = { 17, 1, 6, 4 };
    CHECK(objects::sprite_source(hero.sprite).x == 17);
    CHECK(objects::sprite_source(hero.sprite).width == 6);
    CHECK(hero.world_bounds().width == 6);
    CHECK(hero.world_bounds().height == 4);
    CHECK(hero.world_collider().width == 6);
    hero.sprite.size = { 12, 0 }; // one said, and the other its own
    CHECK(hero.world_bounds().width == 12);
    CHECK(hero.world_bounds().height == 4);
    // A part with no width, or no height, is none.
    hero.sprite.size = {};
<<<<<<< HEAD
    for (const Rectangle none : { Rectangle{ 1, 1, 0, 4 }, Rectangle{ 1, 1, 6, 0 },
                                  Rectangle{ 1, 1, -6, 4 } }) {
=======
    for (const Rectangle none :
         { Rectangle{ 1, 1, 0, 4 }, Rectangle{ 1, 1, 6, 0 }, Rectangle{ 1, 1, -6, 4 } }) {
>>>>>>> ccr-efc98317-t8ebp2-cd
        hero.sprite.source = none;
        CHECK(objects::sprite_source(hero.sprite).x == 16);
        CHECK(hero.world_bounds().width == 16);
    }
}

// ---------------------------------------------------------------------------
// The Area, paused and resumed; and a crowd in one
// ---------------------------------------------------------------------------

namespace {

struct Told {
    std::string said;
<<<<<<< HEAD
    Area &on(rmp::Object &zone, std::function<void(rmp::Object &)> entered = {}) {
=======
    Area &on(rmp::Object &zone, const std::function<void(rmp::Object &)> &entered = {}) {
>>>>>>> ccr-efc98317-t8ebp2-cd
        return zone.add<Area>(
            { .on_enter =
                  [this, entered](rmp::Object &self, rmp::Object &) {
                      said += "enter ";
                      if (entered) entered(self);
                  },
              .on_stay = [this](rmp::Object &, rmp::Object &) { said += "stay "; },
              .on_exit = [this](rmp::Object &, rmp::Object &) { said += "exit "; },
              .on_inside = [this](rmp::Object &, rmp::Object &) { said += "inside "; },
<<<<<<< HEAD
              .on_outside =
                  [this](rmp::Object &, rmp::Object &) { said += "outside "; } });
=======
              .on_outside = [this](rmp::Object &,
                                   rmp::Object &) { said += "outside "; } });
>>>>>>> ccr-efc98317-t8ebp2-cd
    }
    std::string take() { return std::exchange(said, ""); }
};

} // namespace

TEST_CASE_FIXTURE(Fixture, "together: an Area paused by its own on_enter lets in once") {
    World world;
    Told told;
    rmp::Object &zone = box(world, { 50, 50 }, { 40, 40 });
    rmp::Object &visitor = box(world, { 50, 50 }, { 4, 4 });
    bool once = true;
    const Area &area = told.on(zone, [&](rmp::Object &self) {
        if (std::exchange(once, false)) self.enable<Area>(false);
    });
    frame(world);
    CHECK(told.take() == "enter inside ");
    CHECK(area.contains(visitor));
    frames(world, 3);
    CHECK(told.take().empty());
    CHECK(area.contains(visitor));
    zone.enable<Area>();
    frame(world);
    CHECK(told.take() == "stay ");
    visitor.position = { 500, 500 };
    frames(world, 2);
    CHECK(told.take() == "outside exit ");
    CHECK_FALSE(area.contains(visitor));
}

TEST_CASE_FIXTURE(Fixture, "together: whoever came after the pause has not left") {
    // Two are in; a third comes, and lets the Area pause itself in the middle of a
    // pass. Whoever the pass had not got to is where it was.
    for (const bool gone_meanwhile : { false, true }) {
        CAPTURE(gone_meanwhile);
        World world;
        Told told;
        rmp::Object &zone = box(world, { 50, 50 }, { 40, 40 });
        rmp::Object &late = box(world, { 500, 50 }, { 4, 4 }); // before the others
<<<<<<< HEAD
        rmp::Object &one = box(world, { 45, 50 }, { 4, 4 });
=======
        const rmp::Object &one = box(world, { 45, 50 }, { 4, 4 });
>>>>>>> ccr-efc98317-t8ebp2-cd
        rmp::Object &two = box(world, { 55, 50 }, { 4, 4 });
        bool armed = false;
        const Area &area = told.on(zone, [&](rmp::Object &self) {
            if (std::exchange(armed, false)) self.enable<Area>(false);
        });
        frame(world);
        CHECK(told.take() == "enter inside enter inside ");
        armed = true;
        late.position = { 50, 50 };
        frame(world);
        CHECK(told.take() == "enter inside ");
        CHECK(area.overlapping().size() == 3);
        frames(world, 2);
        CHECK(told.take().empty());
        if (gone_meanwhile) two.position = { 500, 90 };
        zone.enable<Area>();
        frame(world);
        CHECK(told.take() == (gone_meanwhile ? "stay stay " : "stay stay stay "));
        frame(world);
        CHECK(told.take() ==
              (gone_meanwhile ? "outside exit stay stay " : "stay stay stay "));
        CHECK(area.contains(one));
        CHECK(area.contains(two) != gone_meanwhile);
    }
}

TEST_CASE_FIXTURE(Fixture, "together: an Area resumed after its turn forgets nobody") {
    // Paused and resumed by an object that is updated after it: the pass runs and its
    // own update did not.
    for (const bool leaves : { false, true }) {
        CAPTURE(leaves);
        World world;
        Told told;
        rmp::Object &zone = box(world, { 50, 50 }, { 40, 40 });
        rmp::Object &visitor = box(world, { 50, 50 }, { 4, 4 });
        told.on(zone);
        frames(world, 2);
        CHECK(told.take() == "enter inside stay ");
        zone.enable<Area>(false);
        rmp::input::detail::begin_frame();
        objects::update(world, STEP);
        zone.enable<Area>();
        if (leaves) visitor.position = { 500, 500 };
        objects::collide(world);
        objects::collect();
        CHECK(told.take() == (leaves ? "" : "stay "));
        frame(world);
        CHECK(told.take() == (leaves ? "outside exit " : "stay "));
        frame(world);
        CHECK(told.take() == (leaves ? "" : "stay "));
    }
}

<<<<<<< HEAD
=======
TEST_CASE_FIXTURE(Fixture, "together: an Area that misses its turns loses nobody") {
    // Two passes with no update between them: who came in one and went in the next is
    // told out, and who went and came back never left.
    World world;
    Told told;
    rmp::Object &zone = box(world, { 50, 50 }, { 40, 40 });
    rmp::Object &stays = box(world, { 45, 50 }, { 4, 4 });
    rmp::Object &passes = box(world, { 500, 50 }, { 4, 4 });
    const Area &area = told.on(zone);
    const auto missed_turn = [&] {
        zone.enable<Area>(false);
        rmp::input::detail::begin_frame();
        objects::update(world, STEP);
        zone.enable<Area>();
        objects::collide(world);
        objects::collect();
    };
    frames(world, 2);
    CHECK(told.take() == "enter inside stay ");
    passes.position = { 55, 50 };
    missed_turn();
    CHECK(told.take() == "stay enter inside ");
    passes.position = { 500, 50 };
    missed_turn();
    CHECK(told.take() == "stay ");
    missed_turn();
    CHECK(told.take() == "stay ");
    frame(world);
    CHECK(told.take() == "outside exit stay ");
    stays.position = { 500, 90 };
    missed_turn();
    CHECK(told.take().empty());
    stays.position = { 45, 50 };
    missed_turn();
    CHECK(told.take() == "stay "); // it was in, and nobody was told that it had left
    frames(world, 2);
    CHECK(told.take() == "stay stay ");
    // One contact a frame, whoever tells of it again.
    zone.get<Area>()->_collision(zone, stays);
    CHECK(told.take() == "stay ");
    zone.get<Area>()->_collision(zone, stays);
    CHECK(told.take().empty());
    CHECK(area.overlapping().size() == 1);
}

TEST_CASE_FIXTURE(Fixture,
                  "together: one number that is none is nowhere, wherever it is") {
    constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
    constexpr float MOST = std::numeric_limits<float>::max();
    const std::vector<std::pair<std::string, std::function<void(rmp::Object &)>>> wrong{
        { "x", [](rmp::Object &o) { o.position.x = NONE; } },
        { "y", [](rmp::Object &o) { o.position.y = NONE; } },
        { "width", [](rmp::Object &o) { o.shape.size.x = NONE; } },
        { "height", [](rmp::Object &o) { o.shape.size.y = NONE; } },
        { "scale x", [](rmp::Object &o) { o.scale.x = NONE; } },
        { "scale y", [](rmp::Object &o) { o.scale.y = NONE; } },
        { "a width past every number",
          [](rmp::Object &o) { o.shape.size.x = 1 / 0.1e-38f; } },
        { "an end past every number",
          [](rmp::Object &o) {
              o.position.x = MOST;
              o.shape.size.x = MOST;
          } },
        { "a bottom past every number",
          [](rmp::Object &o) {
              o.position.y = MOST;
              o.shape.size.y = MOST;
          } },
    };
    for (const auto &[name, mistake] : wrong) {
        CAPTURE(name);
        World world;
        rmp::Object &zone = box(world, { 50, 50 }, { 40, 40 });
        rmp::Object &other = box(world, { 50, 50 }, { 4, 4 });
        int met = 0;
        zone.on_collision([&](rmp::Object &, rmp::Object &) { ++met; });
        frame(world);
        CHECK(met == 1);
        mistake(other);
        frame(world);
        CHECK(met == 1);
        CHECK(zone.alive());
        CHECK(zone.position.x == 50);
        CHECK_FALSE(world.raycast({ .from = { 0, NONE }, .to = { 100, 50 } }));
        CHECK_FALSE(world.raycast({ .from = { NONE, 0 }, .to = { 100, 50 } }));
        CHECK(world.raycast({ .from = { 0, 50 }, .to = { 100, 50 } }));
    }
}

>>>>>>> ccr-efc98317-t8ebp2-cd
TEST_CASE_FIXTURE(Fixture, "together: a crowd in an Area costs what the crowd is") {
    const auto comparisons = [](int people, bool weapon) {
        World world;
        rmp::Object &zone = box(world, { 0, 0 }, { 40000, 40 });
        zone.collision_mask = 2;
        int enters = 0;
        int stays = 0;
        if (weapon) {
            zone.add<Hitbox>(
                { .once_per_target = true,
                  .on_hit = [&](rmp::Object &, rmp::Object &) { ++enters; } });
        } else {
<<<<<<< HEAD
            zone.add<Area>(
                { .on_enter = [&](rmp::Object &, rmp::Object &) { ++enters; },
                  .on_stay = [&](rmp::Object &, rmp::Object &) { ++stays; } });
        }
        for (int i = 0; i < people; ++i) {
            rmp::Object &one =
                box(world, { static_cast<float>(i - people / 2) * 16, 0 }, { 4, 4 });
=======
            zone.add<Area>({ .on_enter = [&](rmp::Object &, rmp::Object &) { ++enters; },
                             .on_stay = [&](rmp::Object &, rmp::Object &) { ++stays; } });
        }
        for (int i = 0; i < people; ++i) {
            rmp::Object &one =
                box(world,
                    { (static_cast<float>(i) - static_cast<float>(people) / 2) * 16, 0 },
                    { 4, 4 });
>>>>>>> ccr-efc98317-t8ebp2-cd
            one.collision_layer = 2;
            one.collision_mask = 0;
            if (weapon) one.add<Health>({ .hp = 9, .invulnerable_for = 0 });
        }
        frames(world, 2);
        CHECK(enters == people);
        stays = 0;
        const std::size_t before = rmp::behavior::detail::handles_compared_for_tests();
        frame(world);
        CHECK(enters == people);
        CHECK(stays == (weapon ? 0 : people));
        return rmp::behavior::detail::handles_compared_for_tests() - before;
    };
    for (const bool weapon : { false, true }) {
        CAPTURE(weapon);
        const std::size_t few = comparisons(256, weapon);
        const std::size_t many = comparisons(2048, weapon);
        CHECK(few <= 256 * 8);
        CHECK(many <= few * 12); // eight times the people
    }
}

TEST_CASE_FIXTURE(Fixture, "together: a list of handles finds what a walk of it does") {
    // Sixteen and seventeen are where the table begins; some of them are destroyed,
    // and their places are given to others.
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 40000, 40 });
    zone.collision_mask = 2;
    const Area &area = zone.add<Area>();
    std::vector<rmp::Handle<rmp::Object>> people;
    for (int round = 0; round < 60; ++round) {
        CAPTURE(round);
        for (int i = 0; i < 1 + round % 3; ++i) {
            rmp::Object &one = box(world, { static_cast<float>(round), 0 }, { 4, 4 });
            one.collision_layer = 2;
            one.collision_mask = 0;
            people.push_back(one.handle<>());
        }
        if (round % 4 == 3) people[static_cast<std::size_t>(round)]->destroy();
        std::erase_if(people, [](const auto &one) { return !one; });
        frame(world);
        CHECK(area.overlapping().size() == people.size());
        for (const auto &one : people) CHECK(area.contains(*one));
        CHECK_FALSE(area.contains(zone));
    }
}

<<<<<<< HEAD
TEST_CASE_FIXTURE(Fixture, "together: a scale that is no number is nowhere, on any axis") {
=======
TEST_CASE_FIXTURE(Fixture,
                  "together: a scale that is no number is nowhere, on any axis") {
>>>>>>> ccr-efc98317-t8ebp2-cd
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const bool disc : { true, false }) {
        for (const bool collider : { true, false }) {
            for (const Vector2 scale :
                 { Vector2{ 1, 1 }, Vector2{ nan, 1 }, Vector2{ 1, nan },
                   Vector2{ nan, nan }, Vector2{ inf, 1 }, Vector2{ 1, -inf } }) {
                CAPTURE(disc);
                CAPTURE(collider);
                CAPTURE(scale.x);
                CAPTURE(scale.y);
                World world;
                rmp::Object &sensor = world.spawn({ .position = { 50, 50 } });
                (collider ? sensor.collider : sensor.shape) =
                    disc ? rmp::circle(8) : rmp::rect({ 16, 16 });
                sensor.scale = scale;
                int enters = 0;
                sensor.add<Area>(
                    { .on_enter = [&](rmp::Object &, rmp::Object &) { ++enters; } });
                const rmp::Object &actor =
                    world.spawn({ .position = { 54, 50 }, .shape = rmp::circle(1) });
                frame(world);
                const bool there = std::isfinite(scale.x) && std::isfinite(scale.y);
                CHECK((sensor.world_collider().width > 0) == there);
                CHECK((enters == 1) == there);
                CHECK(sensor.get<Area>()->contains(actor) == there);
                CHECK(static_cast<bool>(world.raycast({ 30, 50 }, { 48, 50 })) == there);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// The pointer, the Draggable and the scenes
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "together: one press holds one thing") {
    // Let go of A and press B between two frames; with a frame between; and let go of
    // in a scene that covers this one.
    for (const int mode : { 0, 1, 2 }) {
        for (const bool turned : { false, true }) {
            CAPTURE(mode);
            CAPTURE(turned);
            scenes::start(std::make_unique<rmp::Scene>());
            rmp::Scene &scene = rmp::Scene::current();
            scene.camera.position = { 100, 100 };
            if (turned) {
                scene.camera.zoom = 2;
                scene.camera.rotation = 90;
            }
            rmp::Object &a = box(scene, { 60, 100 }, { 12, 12 });
            rmp::Object &b = box(scene, { 140, 100 }, { 12, 12 });
            int rejected = 0;
            a.add<Draggable>({ .return_if_rejected = false,
                               .on_reject = [&](rmp::Object &) { ++rejected; } });
            b.add<Draggable>({ .return_if_rejected = false });
<<<<<<< HEAD
            const Hand hand;
            hand.at({ 60, 100 }, false);
            hand.at({ 60, 100 }, true, true);
            hand.at({ 70, 100 }, true);
            CHECK(a.get<Draggable>()->held());
            if (mode == 1) hand.at({ 70, 100 }, false);
            if (mode == 2) {
                rmp::Scene::push<rmp::Scene>();
                scenes::apply_pending();
                hand.at({ 70, 100 }, false);
                rmp::Scene::pop();
                scenes::apply_pending();
            }
            hand.at({ 140, 100 }, true, true);
            CHECK_FALSE(a.get<Draggable>()->held());
            CHECK(rejected == 1);
            hand.at({ 150, 100 }, true);
            CHECK_FALSE(a.get<Draggable>()->held());
            CHECK(b.get<Draggable>()->held());
            hand.at({ 150, 100 }, false);
=======
            Hand::at({ 60, 100 }, false);
            Hand::at({ 60, 100 }, true, true);
            Hand::at({ 70, 100 }, true);
            CHECK(a.get<Draggable>()->held());
            if (mode == 1) Hand::at({ 70, 100 }, false);
            if (mode == 2) {
                rmp::Scene::push<rmp::Scene>();
                scenes::apply_pending();
                Hand::at({ 70, 100 }, false);
                rmp::Scene::pop();
                scenes::apply_pending();
            }
            Hand::at({ 140, 100 }, true, true);
            CHECK_FALSE(a.get<Draggable>()->held());
            CHECK(rejected == 1);
            Hand::at({ 150, 100 }, true);
            CHECK_FALSE(a.get<Draggable>()->held());
            CHECK(b.get<Draggable>()->held());
            Hand::at({ 150, 100 }, false);
>>>>>>> ccr-efc98317-t8ebp2-cd
            CHECK_FALSE(b.get<Draggable>()->held());
            CHECK(rejected == 1);
            CHECK(a.position.x == doctest::Approx(70).epsilon(0.01));
            CHECK(b.position.x == doctest::Approx(150).epsilon(0.01));
            scenes::shutdown();
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: put down by hand is put down") {
    scenes::start(std::make_unique<rmp::Scene>());
    rmp::Scene &scene = rmp::Scene::current();
    rmp::Object &zone = box(scene, { 100, 100 }, { 20, 20 });
    zone.add<Area>();
    rmp::Object &token = box(scene, { 60, 100 }, { 6, 6 });
    int picks = 0;
    int drops = 0;
    int rejects = 0;
<<<<<<< HEAD
    token.add<Draggable>(
        { .on_pick = [&](rmp::Object &) { ++picks; },
          .on_drop = [&](rmp::Object &, rmp::Object &) { ++drops; },
          .on_reject = [&](rmp::Object &) { ++rejects; } });
    const Hand hand;
    hand.at({ 60, 100 }, false);
    hand.at({ 60, 100 }, true, true);
    hand.at({ 98, 100 }, true);
    REQUIRE(token.get<Draggable>()->held());
    token.get<Draggable>()->drop(token);
    CHECK(token.position.x == 100);
    hand.at({ 135, 100 }, true);
    hand.at({ 135, 100 }, false);
=======
    token.add<Draggable>({ .on_pick = [&](rmp::Object &) { ++picks; },
                           .on_drop = [&](rmp::Object &, rmp::Object &) { ++drops; },
                           .on_reject = [&](rmp::Object &) { ++rejects; } });
    Hand::at({ 60, 100 }, false);
    Hand::at({ 60, 100 }, true, true);
    Hand::at({ 98, 100 }, true);
    REQUIRE(token.get<Draggable>()->held());
    token.get<Draggable>()->drop(token);
    CHECK(token.position.x == 100);
    Hand::at({ 135, 100 }, true);
    Hand::at({ 135, 100 }, false);
>>>>>>> ccr-efc98317-t8ebp2-cd
    CHECK_FALSE(token.get<Draggable>()->held());
    CHECK(token.position.x == 100);
    CHECK(picks == 1);
    CHECK(drops == 1);
    CHECK(rejects == 0);
    // Pressed again, it is picked up again.
<<<<<<< HEAD
    hand.at({ 100, 100 }, true, true);
    hand.at({ 110, 100 }, true);
=======
    Hand::at({ 100, 100 }, true, true);
    Hand::at({ 110, 100 }, true);
>>>>>>> ccr-efc98317-t8ebp2-cd
    CHECK(token.get<Draggable>()->held());
    CHECK(picks == 2);
    // Another one put down by hand lets go of nothing this one holds.
    rmp::Object &other = box(scene, { 10, 10 }, { 6, 6 });
    other.add<Draggable>({ .return_if_rejected = false });
    other.get<Draggable>()->drop(other);
<<<<<<< HEAD
    hand.at({ 120, 100 }, true);
=======
    Hand::at({ 120, 100 }, true);
>>>>>>> ccr-efc98317-t8ebp2-cd
    CHECK(token.get<Draggable>()->held());
}

TEST_CASE_FIXTURE(Fixture, "together: what a Draggable took it gives back") {
    scenes::start(std::make_unique<rmp::Scene>());
    rmp::Scene &scene = rmp::Scene::current();
    rmp::Object &button = box(scene, { 80, 80 }, { 40, 40 });
    rmp::Object &icon = box(scene, { 80, 80 }, { 16, 16 });
    icon.layer = 1;
    int clicks = 0;
    int drags = 0;
    button.on_click([&](rmp::Object &) { ++clicks; });
    button.on_drag([&](rmp::Object &, Vector2) { ++drags; });
<<<<<<< HEAD
    const Hand hand;
    const auto gesture = [&] {
        clicks = drags = 0;
        hand.at({ 80, 80 }, false);
        hand.at({ 80, 80 }, true, true);
        hand.at({ 82, 80 }, true);
        hand.at({ 82, 80 }, false);
=======
    const auto gesture = [&] {
        clicks = drags = 0;
        Hand::at({ 80, 80 }, false);
        Hand::at({ 80, 80 }, true, true);
        Hand::at({ 82, 80 }, true);
        Hand::at({ 82, 80 }, false);
>>>>>>> ccr-efc98317-t8ebp2-cd
    };
    gesture();
    CHECK(clicks == 1);
    CHECK(drags == 1);
    icon.add<Draggable>({ .return_if_rejected = false });
    gesture();
    CHECK(clicks == 0);
    CHECK(drags == 0);
    icon.position = { 80, 80 };
    // Another in its place: there is still one, and it still drags.
    icon.add<Draggable>({ .return_if_rejected = false });
    gesture();
    CHECK(clicks == 0);
    CHECK(icon.position.x == doctest::Approx(82));
    icon.position = { 80, 80 };
    icon.remove<Draggable>();
    gesture();
    CHECK(clicks == 1);
    CHECK(drags == 1);
    CHECK(icon.position.x == 80);
    // An on_drag of the game's own, given since, is the game's.
    icon.add<Draggable>();
    int own = 0;
    icon.on_drag([&](rmp::Object &, Vector2) { ++own; });
    icon.remove<Draggable>();
    gesture();
    CHECK(own == 1);
    CHECK(clicks == 0);
}

TEST_CASE_FIXTURE(Fixture, "together: a Draggable may end from what it tells") {
    // Removed from its own on_pick, and its object destroyed from it.
    for (const bool destroyed : { false, true }) {
        CAPTURE(destroyed);
        scenes::start(std::make_unique<rmp::Scene>());
        rmp::Scene &scene = rmp::Scene::current();
        rmp::Object &icon = box(scene, { 80, 80 }, { 16, 16 });
        icon.add<Draggable>({ .on_pick = [&](rmp::Object &self) {
            if (destroyed) {
                self.destroy();
            } else {
                self.remove<Draggable>();
            }
        } });
<<<<<<< HEAD
        const Hand hand;
        hand.at({ 80, 80 }, false);
        hand.at({ 80, 80 }, true, true);
        hand.at({ 90, 80 }, true);
        hand.at({ 95, 80 }, true);
        hand.at({ 95, 80 }, false);
=======
        Hand::at({ 80, 80 }, false);
        Hand::at({ 80, 80 }, true, true);
        Hand::at({ 90, 80 }, true);
        Hand::at({ 95, 80 }, true);
        Hand::at({ 95, 80 }, false);
>>>>>>> ccr-efc98317-t8ebp2-cd
        CHECK(objects::live_objects(scene).size() == (destroyed ? 0 : 1));
        scenes::shutdown();
    }
}

// ---------------------------------------------------------------------------
// What has to be so of all of them
// ---------------------------------------------------------------------------

namespace {

// A behavior in a world where it has something to do, with others beside it.
struct Kit {
<<<<<<< HEAD
    const char *name;
=======
    std::string name;
>>>>>>> ccr-efc98317-t8ebp2-cd
    std::function<void(World &)> build;
    // How far apart two runs may be when one had more frames than the other: a
    // decision taken in a frame of no time is taken one frame sooner. Nothing, but
    // for what decides by a clock of its own.
    float apart = 0.002f;
};

std::vector<Kit> kits() {
    const auto hero = [](World &world) -> rmp::Object & {
        give_map(world.map,
                 { "..................", "..................", "......##..........",
                   "..................", "##############..##" });
        world.gravity = { 0, 800 };
        rmp::Object &made = box(world, { 40, 60 }, { 8, 8 });
        made.solid = true;
        made.sprite.sheet =
            sheet_with({ "idle", "run", "walk", "jump", "fall", "hurt", "die" }, 3);
        made.collider = rmp::rect({ 8, 8 });
        return made;
    };
    return {
        { "TopDown and Animator",
          [hero](World &world) {
              rmp::Object &o = hero(world);
              fake.devices.keys[KEY_RIGHT] = true;
              o.add<TopDown>({ .speed = 40, .acceleration = 200 });
              o.add<Animator>();
          } },
        { "Platformer and Animator",
          [hero](World &world) {
              rmp::Object &o = hero(world);
              fake.devices.keys[KEY_RIGHT] = true;
              o.add<Platformer>();
              o.add<Animator>();
          } },
        { "Runner and Animator",
          [hero](World &world) {
              rmp::Object &o = hero(world);
              o.add<Runner>();
              o.add<Animator>();
          } },
        { "Patrol on the floor",
          [hero](World &world) {
              rmp::Object &o = hero(world);
              o.gravity_scale = 1;
              o.add<Patrol>({ .speed = 90 });
          } },
        { "Patrol by waypoints, with a wait",
          [](World &world) {
              box(world, { 0, 0 }, { 8, 8 })
                  .add<Patrol>({ .waypoints = { { 0, 0 }, { 20, 0 }, { 20, 9 } },
                                 .speed = 70,
                                 .wait = 0.1f,
                                 .ping_pong = true });
          } },
        { "Chase, Pathfind, Patrol and Hitbox",
          [hero](World &world) {
              rmp::Object &player = hero(world);
              player.add<Health>({ .hp = 50, .invulnerable_for = 0.2f });
              rmp::Object &guard = box(world, { 120, 20 }, { 8, 8 });
              guard.solid = true;
              guard.add<Patrol>({ .waypoints = { { 120, 20 }, { 140, 20 } } });
              guard.add<Chase>({ .target = player.handle<>(), .speed = 80 });
              guard.add<Pathfind>();
              guard.add<Hitbox>({ .knockback = 20 });
          },
          5 },
        { "Shooter, bullets and Health",
          [](World &world) {
              rmp::Object &target = box(world, { 100, 0 }, { 20, 20 });
              target.add<Health>({ .hp = 40, .invulnerable_for = 0 });
              rmp::Object &gun = box(world, { 0, 0 }, { 8, 8 });
              gun.add<Shooter>({ .automatic = true,
                                 .every = 0.1f,
                                 .target = target.handle<>(),
                                 .count = 3,
                                 .spread = 20 });
          },
          1 },
        { "Orbit and Area",
          [](World &world) {
              rmp::Object &zone = box(world, { 0, 0 }, { 60, 60 });
              zone.add<Area>(
                  { .on_enter = [](rmp::Object &self, rmp::Object &) { ++self.layer; },
<<<<<<< HEAD
                    .on_exit = [](rmp::Object &self, rmp::Object &) {
                        self.layer += 100;
                    } });
=======
                    .on_exit = [](rmp::Object &self,
                                  rmp::Object &) { self.layer += 100; } });
>>>>>>> ccr-efc98317-t8ebp2-cd
              box(world, { 0, 0 }, { 6, 6 })
                  .add<Orbit>({ .point = { 30, 0 },
                                .radius = 40,
                                .degrees_per_second = 400,
                                .face = Face::OUTWARD });
          } },
        { "Collectible with a magnet",
          [](World &world) {
              rmp::Object &player = box(world, { 0, 0 }, { 8, 8 });
              player.velocity = { 30, 0 };
              for (int i = 0; i < 6; ++i)
                  box(world, { static_cast<float>(i) * 25, 20 }, { 4, 4 })
                      .add<Collectible>({ .magnet = 30 });
          } },
        { "Ball between paddles",
          [](World &world) {
              wall(world, { -60, 0 }, { 8, 80 });
              wall(world, { 60, 0 }, { 8, 80 });
              rmp::Object &ball =
                  world.spawn({ .shape = rmp::circle(4), .velocity = { 200, 35 } });
              ball.bounds = { -100, -60, 200, 120 };
<<<<<<< HEAD
              ball.add<Ball>();
=======
              ball.add<Ball>(
                  { .speed_up = 1 }); // a bounce a contact, and there is one a frame
>>>>>>> ccr-efc98317-t8ebp2-cd
          } },
        { "StateMachine that turns a Patrol on and off",
          [](World &world) {
              rmp::Object &o = box(world, { 0, 0 }, { 8, 8 });
              o.add<Patrol>({ .waypoints = { { 0, 0 }, { 50, 0 } } });
<<<<<<< HEAD
              StateMachine &brain = o.add<StateMachine>();
=======
              auto &brain = o.add<StateMachine>();
>>>>>>> ccr-efc98317-t8ebp2-cd
              brain.states.push_back({ .name = "walk", .enables = kinds<Patrol>() });
              brain.states.push_back({ .name = "rest" });
              brain.transitions.push_back(
                  { .from = "walk", .to = "rest", .when = [](rmp::Object &self) {
                       return self.get<StateMachine>()->seconds_in_state() > 0.3f;
                   } });
              brain.transitions.push_back(
                  { .from = "rest", .to = "walk", .when = [](rmp::Object &self) {
                       return self.get<StateMachine>()->seconds_in_state() > 0.2f;
                   } });
          },
          20 },
    };
}

// Everything about an object a player could see, its place apart.
struct Seen {
    Vector2 at{};
    std::string how;
};

std::vector<Seen> look_at(const World &world, bool pictures = true) {
    std::vector<Seen> all;
<<<<<<< HEAD
    char line[200];
    for (const rmp::Object *o : objects::live_objects(world)) {
        const rmp::Ref<Health> health = o->get<Health>();
        std::snprintf(line, sizeof line, "r%.1f f%d s%.2f l%d hp%d %s %d %d",
                      static_cast<double>(o->rotation), o->flip_x ? 1 : 0,
                      static_cast<double>(o->scale.x), o->layer,
                      health ? health->hp : -1, std::string(o->sprite.playing()).c_str(),
                      pictures ? o->sprite.frame_index() : 0,
                      o->sprite.finished() ? 1 : 0);
        all.push_back({ o->position, line });
=======
    std::array<char, 200> line{};
    for (const auto *o : objects::live_objects(world)) {
        const rmp::Ref<Health> health = o->get<Health>();
        std::snprintf(line.data(), line.size(), "r%.1f f%d s%.2f l%d hp%d %s %d %d",
                      static_cast<double>(o->rotation), o->flip_x ? 1 : 0,
                      static_cast<double>(o->scale.x), o->layer, health ? health->hp : -1,
                      std::string(o->sprite.playing()).c_str(),
                      pictures ? o->sprite.frame_index() : 0,
                      o->sprite.finished() ? 1 : 0);
        all.push_back({ o->position, line.data() });
>>>>>>> ccr-efc98317-t8ebp2-cd
    }
    return all;
}

// What is not the same in two of them, in words; nothing when they are.
std::string difference(const std::vector<Seen> &a, const std::vector<Seen> &b,
                       float apart, bool places_only = false) {
    if (a.size() != b.size() && !places_only)
        return std::to_string(a.size()) + " objects and " + std::to_string(b.size());
    // Of one that decides by a clock, whoever was there from the start: which of its
    // bullets is the third one is another matter.
    const std::size_t these = places_only ? 2 : a.size();
    for (std::size_t i = 0; i < std::min({ these, a.size(), b.size() }); ++i) {
        const std::string who = "object " + std::to_string(i) + ": ";
        const auto said = [](const Seen &one) {
            return std::to_string(one.at.x) + "," + std::to_string(one.at.y) + " " +
                one.how;
        };
        // Not `> apart`: a place that is no number is a difference.
<<<<<<< HEAD
        const bool near = std::hypot(a[i].at.x - b[i].at.x, a[i].at.y - b[i].at.y) <= apart;
=======
        const bool near =
            std::hypot(a[i].at.x - b[i].at.x, a[i].at.y - b[i].at.y) <= apart;
>>>>>>> ccr-efc98317-t8ebp2-cd
        if (!near || (!places_only && a[i].how != b[i].how))
            return who + said(a[i]) + " and " + said(b[i]);
    }
    return "";
}

} // namespace

TEST_CASE_FIXTURE(Fixture, "together: a frame of no time changes nothing, for anybody") {
    // Coming back to a window, and a game that stops its clock, give one.
    for (const Kit &kit : kits()) {
        for (const int every : { 1, 7 }) {
            const std::string name = kit.name;
            CAPTURE(name);
            CAPTURE(every);
            const auto play = [&](bool idle) {
                fake.devices = rmp::input::detail::DeviceState{};
                World world;
                kit.build(world);
                std::vector<std::vector<Seen>> seen;
                for (int i = 0; i < 150; ++i) {
                    if (idle && i % every == 0) frame(world, 0);
                    frame(world);
                    // Which picture of a tag it is on follows from when the tag was
                    // chosen, and that may be a frame sooner.
                    seen.push_back(look_at(world, false));
                }
                return seen;
            };
            const auto plain = play(false);
            const auto idle = play(true);
            for (std::size_t i = 0; i < plain.size(); ++i) {
                const std::string wrong =
                    difference(plain[i], idle[i], kit.apart, kit.apart > 0.5f);
                CAPTURE(i);
                CHECK(wrong == "");
                if (!wrong.empty()) break;
            }
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "together: the same world plays the same way twice") {
    for (const Kit &kit : kits()) {
        const std::string name = kit.name;
        CAPTURE(name);
        const auto play = [&] {
            fake.devices = rmp::input::detail::DeviceState{};
            World world;
            kit.build(world);
            frames(world, 200);
            return look_at(world);
        };
        const auto first = play();
        CHECK(difference(first, play(), 0) == "");
    }
}

TEST_CASE_FIXTURE(Fixture, "together: a scene that was covered goes on where it was") {
    for (const Kit &kit : kits()) {
        const std::string name = kit.name;
        CAPTURE(name);
        const auto play = [&](int covered) {
            fake.devices = rmp::input::detail::DeviceState{};
            scenes::start(std::make_unique<World>());
            auto &world = static_cast<World &>(rmp::Scene::current());
            kit.build(world);
            const auto step = [] {
                rmp::input::detail::begin_frame();
                scenes::update(STEP);
                scenes::apply_pending();
            };
            for (int i = 0; i < 40; ++i) step();
            if (covered > 0) {
                rmp::Scene::push<rmp::Scene>();
                scenes::apply_pending();
                for (int i = 0; i < covered; ++i) step();
                rmp::Scene::pop();
                scenes::apply_pending();
            }
            for (int i = 0; i < 40; ++i) step();
            const auto seen = look_at(world);
            scenes::shutdown();
            return seen;
        };
        CHECK(difference(play(0), play(25), 0) == "");
    }
}
