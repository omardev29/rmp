// ===========================================================================
// The map is solid: a solid object that moves is stopped by its solid cells.
//
// rmp/tilemap.h promised it from the day the map arrived ("collides against
// its solid tiles"), and nothing did it: the collision pass knew objects and
// nothing else, so a player dropped into a level fell through the floor. It
// went unnoticed because no game used a map until the platformer of phase
// 12B. These tests are what would have said so.
//
// The maps are LDtk projects built inline from a picture -- '#' is a solid
// cell, '.' is empty, 'w' is an IntGrid value that is not solid -- so each
// test shows the level it runs in.
// ===========================================================================

#include <doctest.h>

#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/tilemap/tilemap_internal.h"

#include <rmp/behavior.h>
#include <rmp/ecs.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/tilemap.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

class World : public rmp::Scene {
public:
    ~World() override { rmp::objects::detail::release_scene(*this); }
};

// The fake device the input seam reads. The dot says "file state".
struct {
    rmp::input::detail::DeviceState devices;
} fake;
void fake_sample(rmp::input::detail::DeviceState &out) { out = fake.devices; }

struct Fixture {
    Fixture() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
        rmp::input::detail::reset();
        fake.devices = rmp::input::detail::DeviceState{};
        rmp::input::detail::set_sample_provider(fake_sample);
    }
    ~Fixture() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
        rmp::input::detail::reset();
        fake.devices = rmp::input::detail::DeviceState{};
    }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
};

constexpr int CELL = 16;
constexpr float DELTA = 1.0f / 60;

// A one-level LDtk project of `rows`, 16 px cells, its level at `origin`.
std::string project_of(const std::vector<std::string> &rows, Vector2 origin = {}) {
    const int h = static_cast<int>(rows.size());
    const int w = static_cast<int>(rows[0].size());
    std::string csv;
    for (const std::string &row : rows) {
        for (const char c : row) {
            if (!csv.empty()) csv += ',';
            csv += c == '#' ? "1" : (c == 'w' ? "2" : "0");
        }
    }
    const std::string cells = std::to_string(CELL);
    return R"({"defs":{"layers":[{"uid":1,"identifier":"Collisions","type":"IntGrid",)"
           R"("gridSize":16,"intGridValues":[{"value":1,"identifier":"Solid"},)"
           R"({"value":2,"identifier":"water"}]}],"tilesets":[]},)"
           R"("worldLayout":"Free","levels":[{"identifier":"Level","worldX":)" +
        std::to_string(static_cast<int>(origin.x)) + R"(,"worldY":)" +
        std::to_string(static_cast<int>(origin.y)) + R"(,"pxWid":)" +
        std::to_string(w * CELL) + R"(,"pxHei":)" + std::to_string(h * CELL) +
        R"(,"layerInstances":[{"__identifier":"Collisions","__type":"IntGrid",)"
        R"("__gridSize":)" +
        cells + R"(,"__cWid":)" + std::to_string(w) + R"(,"__cHei":)" +
        std::to_string(h) + R"(,"layerDefUid":1,"intGridCsv":[)" + csv + "]}]}]}";
}

void load(World &world, const std::vector<std::string> &rows, Vector2 origin = {}) {
    const std::string text = project_of(rows, origin);
    rmp::tilemap::detail::Access::adopt(
        world.map,
        rmp::tilemap::detail::parse_map(text.data(), static_cast<int>(text.size()),
                                        "test.ldtk"));
    REQUIRE(world.map.valid());
}

void frame(const rmp::Scene &scene, float delta = DELTA) {
    rmp::input::detail::begin_frame();
    rmp::objects::detail::update(scene, delta);
    rmp::objects::detail::collide(scene);
    rmp::objects::detail::collect();
}

// A solid, falling box: 10 wide, 20 tall, gravity on.
rmp::Object &faller(World &world, Vector2 at) {
    rmp::Object &o = world.spawn({ .position = at, .shape = rmp::rect({ 10, 20 }) });
    o.solid = true;
    o.gravity_scale = 1;
    return o;
}

float bottom_of(const rmp::Object &o) {
    const Rectangle b = o.world_collider();
    return b.y + b.height;
}

std::vector<std::string> room() {
    return {
        // 0123456789
        "##########", // 0
        "#........#", // 1
        "#........#", // 2
        "#........#", // 3
        "#........#", // 4
        "#........#", // 5
        "#........#", // 6
        "##########", // 7: the floor's top is at y = 112
    };
}

} // namespace

TEST_SUITE("map collision") {
    TEST_CASE("touching a solid cell is not being in it") {
        World world;
        load(world, room());
        // Flush on the floor, flush against the left wall, flush against the
        // right one: not in.
        CHECK_FALSE(world.map.solid_in({ 16, 92, 10, 20 }));
        CHECK_FALSE(world.map.solid_in({ 134, 92, 10, 20 }));
        CHECK(world.map.solid_in({ 134.01f, 92, 10, 20 }));
        // A hundredth of a pixel into either: in.
        CHECK(world.map.solid_in({ 16, 92.01f, 10, 20 }));
        CHECK(world.map.solid_in({ 15.99f, 92, 10, 20 }));
        // A rectangle with no area is the cell its corner is in.
        CHECK(world.map.solid_in({ 16, 112, 0, 0 }));
        CHECK_FALSE(world.map.solid_in({ 16, 111.9f, 0, 0 }));
        // Absurd rectangles are answered, not looped over.
        CHECK(world.map.solid_in({ -1e9f, -1e9f, 2e9f, 2e9f }));
        CHECK_FALSE(world.map.solid_in({ NAN, 0, 10, 10 }));
        CHECK_FALSE(world.map.solid_in({ 0, 0, INFINITY, 10 }));
        CHECK_FALSE(world.map.solid_in({ 32, 32, -5, 10 }));
    }

    TEST_CASE(
        "touching a cell that is not a power of two wide is not being in it either") {
        // property: tilemap's counterexample (RC seed 2). solid_in() made a
        // far edge as the near edge in cells plus the size in cells, two
        // float quotients by 12 that do not divide: -37/12 + 49/12 summed to
        // 1.0000001, and a box whose bottom rests on row 1 was IN row 1.
        auto data = std::make_unique<rmp::tilemap::detail::MapData>();
        data->origin = Vector2{ -512, -512 };
        data->tile_width = 12;
        data->tile_height = 12;
        rmp::tilemap::detail::Layer layer;
        layer.width = 2;
        layer.height = 2;
        layer.cell_width = 12;
        layer.cell_height = 12;
        layer.offset = Vector2{ -64, -64 }; // the grid's (0,0) at -576
        layer.gids.assign(4, 0);
        layer.solid_cells = { false, false, false, true }; // cell (1, 1) alone
        data->layers.push_back(std::move(layer));
        rmp::Tilemap map;
        rmp::tilemap::detail::Access::adopt(
            map,
            rmp::tilemap::detail::MapPtr(data.release(),
                                         &rmp::tilemap::detail::free_map));
        // Resting on the cell's top (-564), and a quarter pixel into it.
        CHECK_FALSE(map.solid_in({ -588, -613, 96, 49 }));
        CHECK(map.solid_in({ -588, -613, 96, 49.25f }));
        // Flush against its left side (-564), and a quarter pixel into it.
        CHECK_FALSE(map.solid_in({ -601, -560, 37, 4 }));
        CHECK(map.solid_in({ -601, -560, 37.25f, 4 }));
    }

    TEST_CASE_FIXTURE(Fixture, "a solid object falls onto the floor and stays there") {
        World world;
        load(world, room());
        const rmp::Object &box = faller(world, { 80, 40 });
        for (int i = 0; i < 120; ++i) frame(world);
        CHECK(bottom_of(box) == doctest::Approx(112).epsilon(0.0001));
        CHECK(bottom_of(box) <= 112.0f); // on it, never in it
        CHECK(box.velocity.y == doctest::Approx(0));
        CHECK(box.position.x == doctest::Approx(80)); // and nothing sideways
    }

    TEST_CASE_FIXTURE(Fixture, "faster than a cell per frame, it still lands") {
        // 3000 px/s at 60 Hz is 50 px a frame: three cells. A floor one cell
        // thick is crossed in a single step unless the move is divided.
        World world;
        load(world,
             { "..........", "..........", "..........", "..........", "..........",
               "..........", "##########", ".........." });
        rmp::Object &box = faller(world, { 80, 10 });
        box.gravity_scale = 0;
        box.velocity = { 0, 3000 };
        for (int i = 0; i < 10; ++i) frame(world);
        CHECK(bottom_of(box) == doctest::Approx(96).epsilon(0.0001));
        CHECK(box.velocity.y == doctest::Approx(0));
    }

    TEST_CASE_FIXTURE(Fixture, "running along a floor of tiles never catches on a seam") {
        // The floor is ten separate cells. Pushed into it by gravity every
        // frame and running at 300 px/s, the box must cross every seam at
        // full speed. A per-cell push-out stops it dead at the first one,
        // where the shortest way out of the next cell is sideways.
        World world;
        load(world, room());
        rmp::Object &box = faller(world, { 24, 101.99f });
        for (int i = 0; i < 10; ++i) frame(world); // settle
        box.velocity.x = 300;
        const float start = box.position.x;
        for (int i = 0; i < 20; ++i) {
            box.velocity.x = 300;
            frame(world);
            CHECK(box.velocity.x == doctest::Approx(300));
        }
        CHECK(box.position.x ==
              doctest::Approx(start + (300 * 20 * DELTA)).epsilon(0.001));
        CHECK(bottom_of(box) == doctest::Approx(112).epsilon(0.0001));
    }

    TEST_CASE_FIXTURE(Fixture,
                      "a wall stops the axis that runs into it, and only that one") {
        World world;
        load(world, room());
        rmp::Object &box = faller(world, { 120, 40 });
        box.gravity_scale = 0;
        box.velocity = { 600, 60 };
        for (int i = 0; i < 10; ++i) frame(world);
        // The right wall's left face is at x = 144; the box is 10 wide.
        CHECK(box.position.x == doctest::Approx(139).epsilon(0.0001));
        CHECK(box.velocity.x == doctest::Approx(0));
        CHECK(box.velocity.y == doctest::Approx(60)); // still sliding down
        CHECK(box.position.y == doctest::Approx(40 + (60 * 10 * DELTA)).epsilon(0.001));
    }

    TEST_CASE_FIXTURE(Fixture, "the ceiling stops a jump") {
        World world;
        load(world, room());
        rmp::Object &box = faller(world, { 80, 60 });
        box.gravity_scale = 0;
        box.velocity = { 0, -900 };
        for (int i = 0; i < 10; ++i) frame(world);
        // The ceiling's underside is at y = 16; the box is 20 tall.
        CHECK(box.position.y == doctest::Approx(26).epsilon(0.0001));
        CHECK(box.velocity.y == doctest::Approx(0));
    }

    TEST_CASE_FIXTURE(Fixture,
                      "only solid, movable objects: a coin and a moved platform pass") {
        World world;
        load(world, room());
        rmp::Object &coin =
            world.spawn({ .position = { 80, 40 }, .shape = rmp::rect({ 8, 8 }) });
        coin.gravity_scale = 1; // not solid: falls through, like a trigger would
        rmp::Object &platform =
            world.spawn({ .position = { 80, 40 }, .shape = rmp::rect({ 32, 8 }) });
        platform.solid = true;
        platform.immovable = true; // the game moves it; the map does not stop it
        platform.velocity = { 0, 600 };
        for (int i = 0; i < 60; ++i) frame(world);
        CHECK(coin.position.y > 128);
        CHECK(platform.position.y > 128);
    }

    TEST_CASE_FIXTURE(Fixture, "an IntGrid value that is not solid is not a floor") {
        World world;
        load(world,
             { "..........", "..........", "..........", "..........", "..........",
               "..........", "wwwwwwwwww", "##########" });
        const rmp::Object &box = faller(world, { 80, 40 });
        for (int i = 0; i < 120; ++i) frame(world);
        CHECK(bottom_of(box) ==
              doctest::Approx(112).epsilon(0.0001)); // through the water
    }

    TEST_CASE_FIXTURE(Fixture,
                      "pushed into the floor, it comes back out the shortest way") {
        // The collision pass separates objects without looking at the map,
        // so one can end a frame inside a cell. Left there, both axes would
        // be blocked from the first step and it would never move again.
        World world;
        load(world, room());
        rmp::Object &box = faller(world, { 80, 107 }); // 5 px into the floor
        box.gravity_scale = 0;
        frame(world);
        CHECK(bottom_of(box) == doctest::Approx(112).epsilon(0.0001));
        CHECK(box.position.x == doctest::Approx(80)); // up, not sideways
        box.velocity.x = 120;
        frame(world);
        CHECK(box.position.x == doctest::Approx(82).epsilon(0.001)); // and free to go
    }

    TEST_CASE_FIXTURE(Fixture,
                      "out of a corner it goes UP when up is as short as sideways") {
        // A box 3 px into the top-left corner of a lone block: 3 px up or
        // 3 px left would both free it. Up, because the commonest way into a
        // cell is being pushed down into the floor.
        World world;
        load(world,
             { "..........", "..........", "..........", "..........", "....#.....",
               "..........", "..........", ".........." });
        rmp::Object &box =
            world.spawn({ .position = { 62, 62 }, .shape = rmp::rect({ 10, 10 }) });
        box.solid = true;
        frame(world);
        CHECK(box.position.x == doctest::Approx(62));
        CHECK(box.position.y == doctest::Approx(59).epsilon(0.0001));
    }

    TEST_CASE_FIXTURE(Fixture, "a jump that reaches a ledge's corner lands on it") {
        // Across first, then down: moving 4 px right and 4 px down onto the
        // top-left corner of a ledge, the across part is still above the
        // ledge and the down part lands on it. The other order goes down
        // first, alongside the ledge, and then hits its side -- the jump that
        // visibly made it falls off.
        World world;
        load(world,
             { "..........", "..........", "..........", "..........", "..........",
               "..........", ".....#####", ".........." });
        rmp::Object &box =
            world.spawn({ .position = { 73, 85 }, .shape = rmp::rect({ 10, 20 }) });
        box.solid = true;
        box.velocity = { 240, 240 }; // 4 px a frame each way
        frame(world);
        CHECK(bottom_of(box) == doctest::Approx(96).epsilon(0.0001));
        CHECK(box.position.x == doctest::Approx(77));
        CHECK(box.velocity.y == doctest::Approx(0));
        CHECK(box.velocity.x == doctest::Approx(240));
    }

    TEST_CASE_FIXTURE(Fixture,
                      "pushed into a thin wall by something moving, it stays this side") {
        // A platform the game moves by hand (immovable, solid) shoves the box
        // into a wall one cell thick. Separation does not look at the map, and
        // once the box was more than halfway in, "the shortest way out" was
        // the far side: it came out through the wall. The map outranks a
        // push now, and the box stays against the near face.
        World world;
        load(world,
             { "..........", "..........", "..........", "..........", "..........",
               "..........", ".....#....", "##########" });
        rmp::Object &box =
            world.spawn({ .position = { 70, 102 }, .shape = rmp::rect({ 10, 20 }) });
        box.solid = true;
        rmp::Object &pusher =
            world.spawn({ .position = { 40, 102 }, .shape = rmp::rect({ 30, 20 }) });
        pusher.solid = true;
        pusher.immovable = true;
        pusher.velocity = { 180, 0 }; // 3 px a frame, into the box and the wall
        float furthest = 0;
        for (int i = 0; i < 40; ++i) {
            frame(world);
            furthest = std::max(furthest, box.position.x);
        }
        // The wall's near face is x = 80; the box is 10 wide.
        CHECK(furthest <= 75.01f);
        CHECK_FALSE(world.map.solid_in(box.world_collider()));
    }

    TEST_CASE_FIXTURE(Fixture, "a corridor as wide as the box is a way out of the wall") {
        // Issue #147. The way out was looked for a pixel at a time, from wherever the
        // box was: with the one place it fits in between two of them, it was passed by
        // on every side, and the box was buried where it stood.
        const std::vector<std::string> shaft{ "##.##", "##.##", "##.##", "##.##",
                                              "##.##" };
        const std::vector<std::string> hall{ "#####", "#####", ".....", "#####",
                                             "#####" };
        for (const bool down : { true, false }) {
            for (int eighths = -56; eighths <= 56; ++eighths) {
                CAPTURE(down);
                CAPTURE(eighths);
                World world;
                load(world, down ? shaft : hall);
                const float off = static_cast<float>(eighths) / 8 +
                    (eighths % 3 == 0 ? 0.0317f : 0); // and off the eighths
                rmp::Object &box =
                    world.spawn({ .position = down ? Vector2{ 40 + off, 40 }
                                                   : Vector2{ 40, 40 + off },
                                  .shape = rmp::rect({ 16, 16 }) });
                box.solid = true;
                box.velocity = down ? Vector2{ 0, 60 } : Vector2{ 60, 0 };
                frame(world);
                CHECK_FALSE(world.map.solid_in(box.world_collider()));
                CHECK((down ? box.position.x : box.position.y) == doctest::Approx(40));
                CHECK((down ? box.position.y : box.position.x) == doctest::Approx(41));
            }
        }
    }

    TEST_CASE_FIXTURE(Fixture,
                      "the way out of a wall is the shortest, to its very edge") {
        // By every side of a block, from any depth: flush against it, and no further.
        struct Way {
            Vector2 at; // the centre, in the block or half in it
            Vector2 out;
        };
        for (const Way &way :
             { Way{ { 80, 57.3f }, { 80, 54 } }, // the block is y 64 to 80
               Way{ { 80, 86.4f }, { 80, 90 } },
               Way{ { 61.2f, 72 }, { 59, 72 } }, // and x 64 to 96
               Way{ { 98.9f, 72 }, { 101, 72 } },
               Way{ { 80, 72 }, { 80, 54 } } }) { // as far: up
            CAPTURE(way.at.x);
            CAPTURE(way.at.y);
            World world;
            load(world,
                 { "..........", "..........", "..........", "..........", "....##....",
                   "..........", ".........." });
            rmp::Object &box =
                world.spawn({ .position = way.at, .shape = rmp::rect({ 10, 20 }) });
            box.solid = true;
            frame(world);
            CHECK_FALSE(world.map.solid_in(box.world_collider()));
            CHECK(box.position.x == doctest::Approx(way.out.x).epsilon(1e-6));
            CHECK(box.position.y == doctest::Approx(way.out.y).epsilon(1e-6));
        }
    }

    TEST_CASE_FIXTURE(Fixture,
                      "what stops a fast one on its way does not put it in a wall") {
        // The map was walked along the way it meant to go. Something solid turned it
        // aside before the end of that, along a face -- and where the face leads
        // nobody had looked.
        for (const bool wall_first : { true, false }) {
            CAPTURE(wall_first);
            World world;
            load(world,
                 { "..........", "..........", "..........", "..........", "..........",
                   "...#......", "..........", ".........." });
            const auto wall = [&world] {
                rmp::Object &made = world.spawn(
                    { .position = { 62, 60 }, .shape = rmp::rect({ 4, 120 }) });
                made.solid = true;
                made.immovable = true;
            };
            if (wall_first) wall();
            rmp::Object &box =
                world.spawn({ .position = { 30, 30 }, .shape = rmp::rect({ 10, 10 }) });
            box.solid = true;
            box.velocity = { 3600, 3600 }; // to (90, 90), which is free
            if (!wall_first) wall();
            frame(world);
            CHECK_FALSE(world.map.solid_in(box.world_collider()));
            CHECK(box.position.x == doctest::Approx(55).epsilon(0.001)); // the face
            CHECK(box.position.y ==
                  doctest::Approx(55).epsilon(0.001)); // where it met it
            // It goes on along the face as far as the cell below lets it.
            for (int i = 0; i < 3; ++i) frame(world);
            CHECK(box.position.x == doctest::Approx(55).epsilon(0.001));
            CHECK(box.position.y == doctest::Approx(75).epsilon(0.001)); // on row 5
        }
        // A lift too fast to see, with somebody between it and the ceiling: a crush
        // for the game to resolve, and nobody is in the ceiling.
        World world;
        load(world, room());
        rmp::Object &rider =
            world.spawn({ .position = { 80, 40 }, .shape = rmp::rect({ 10, 10 }) });
        rider.solid = true;
        rmp::Object &lift =
            world.spawn({ .position = { 80, 90 }, .shape = rmp::rect({ 40, 4 }) });
        lift.solid = true;
        lift.immovable = true;
        lift.velocity = { 0, -3900 }; // 65 up, to 25
        frame(world);
        CHECK_FALSE(world.map.solid_in(rider.world_collider()));
        CHECK(rider.position.x == doctest::Approx(80));
    }

    TEST_CASE_FIXTURE(Fixture, "buried with no way out, it stays where it is") {
        // Deeper in solid cells than a cell plus its own size, in every
        // direction: there is no right answer. It used to move freely, and
        // gravity took it down through every row of the map.
        World world;
        load(world,
             { "##########", "##########", "##########", "##########", "##########",
               "##########", "##########", "##########" });
        const rmp::Object &box = faller(world, { 80, 64 });
        for (int i = 0; i < 120; ++i) frame(world);
        CHECK(box.position.x == doctest::Approx(80));
        CHECK(box.position.y == doctest::Approx(64));
        CHECK(box.velocity.y == doctest::Approx(0));
    }

    TEST_CASE_FIXTURE(Fixture,
                      "an absurd velocity costs a bounded frame and nothing undefined") {
        // 1e13 px/s is a step count past INT_MAX: the cast was undefined, and
        // a merely huge one was a million solid_in() calls in one frame.
        World world;
        load(world, room());
        rmp::Object &box = faller(world, { 80, 40 });
        box.gravity_scale = 0;
        box.velocity = { 1e13f, 3e8f };
        const auto start = std::chrono::steady_clock::now();
        frame(world);
        const double ms = std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - start)
                              .count();
        CHECK(std::isfinite(box.position.x));
        CHECK(std::isfinite(box.position.y));
        CHECK(ms < 200);
    }

    TEST_CASE_FIXTURE(Fixture, "the map is where the level is in the world") {
        World world;
        load(world, room(), { 1000, -500 });
        const rmp::Object &box = faller(world, { 1080, -460 });
        for (int i = 0; i < 120; ++i) frame(world);
        CHECK(bottom_of(box) == doctest::Approx(-388).epsilon(0.0001)); // -500 + 112
    }

    TEST_CASE_FIXTURE(
        Fixture, "Platformer stands on the map, jumps from it, and even off a ledge") {
        World world;
        load(world,
             { "..........", "..........", "..........", "..........", "..........",
               "..........", "....######", ".........." });
        rmp::Object &player =
            world.spawn({ .position = { 120, 60 }, .shape = rmp::rect({ 10, 20 }) });
        const auto &platformer =
            player.add<rmp::behavior::Platformer>({ .gravity = 1500, .jump = 400 });
        for (int i = 0; i < 90; ++i) frame(world);
        CHECK(bottom_of(player) == doctest::Approx(96).epsilon(0.0001));
        CHECK(platformer.grounded());
        CHECK(player.velocity.y == doctest::Approx(0));

        fake.devices.keys[KEY_SPACE] = true; // ui_accept
        frame(world);
        fake.devices.keys[KEY_SPACE] = false;
        CHECK_FALSE(platformer.grounded());
        for (int i = 0; i < 4; ++i) frame(world);
        CHECK(bottom_of(player) < 90); // in the air
        for (int i = 0; i < 90; ++i) frame(world);
        CHECK(platformer.grounded()); // and back down

        // Half over the ledge at x = 64: the centre is over the gap, the
        // right half over the floor. The map holds it up, so it is ground --
        // or it would be held up and unable to jump.
        player.position.x = 62;
        frame(world);
        CHECK(bottom_of(player) == doctest::Approx(96).epsilon(0.0001));
        CHECK(platformer.grounded());
        // Past the ledge, it falls.
        player.position.x = 50;
        for (int i = 0; i < 30; ++i) frame(world);
        CHECK(bottom_of(player) > 100);
        CHECK_FALSE(platformer.grounded());
    }
}

TEST_CASE_FIXTURE(Fixture, "map substeps keep their distance far from the origin") {
    World world;
    constexpr float ORIGIN = 131072;
    load(world, { "........#" }, { ORIGIN, 0 });
    constexpr float START = ORIGIN + 25.25f;
    const auto moved = rmp::ecs::move_box(world.map, { START, 7, 2, 2 }, { 100.5f, 0 });
    CHECK_FALSE(moved.right);
    CHECK(moved.box.x - START == 100.5f);
    auto &actor =
        world.spawn({ .position = { START + 1, 8 }, .shape = rmp::rect({ 2, 2 }) });
    actor.solid = true;
    actor.velocity.x = 6432;
    frame(world, 1.0f / 64);
    CHECK(actor.position.x - (START + 1) == 100.5f);
    CHECK(actor.velocity.x == 6432);
}

TEST_CASE_FIXTURE(Fixture, "the first wall rejects nonfinite segment endpoints") {
    World world;
    load(world, { ".#." });
    const auto &data = *rmp::tilemap::detail::Access::data(world.map);
    constexpr float BAD = std::numeric_limits<float>::quiet_NaN();
    for (const Vector2 point : { Vector2{ BAD, 8 }, Vector2{ 8, BAD } }) {
        CHECK_FALSE(rmp::tilemap::detail::first_wall(data, point, { 40, 8 }));
        CHECK_FALSE(rmp::tilemap::detail::first_wall(data, { 40, 8 }, point));
    }
    const auto hit = rmp::tilemap::detail::first_wall(data, { 40, 8 }, { 8, 8 });
    REQUIRE(hit.has_value());
    CHECK(*hit == 0.25f);
}

TEST_CASE_FIXTURE(Fixture, "map contact stops at either rounding boundary") {
    World world;
    load(world, { "..#" });
    // Touch the wall exactly. With an even and an odd mantissa, the
    // midpoint rounds once to the last clear x and once to the first hit.
    for (const float x : { 30.0f, std::nextafter(30.0f, 32.0f) }) {
        const float gap = std::nextafter(x, 32.0f) - x;
        const auto moved = rmp::ecs::move_box(world.map, { x, 4, 32 - x, 4 }, { gap, 0 });
        CHECK(moved.right);
        CHECK(moved.box.x == x);
    }
}
