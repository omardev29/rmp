// ===========================================================================
// The behaviors of the catalogue's second and third parts -- Area, Hitbox,
// Collectible, Shooter, Orbit, Animator, Draggable, Patrol, Pathfind, Chase
// and StateMachine -- rmp::find_path(), Object::enable<B>() and
// rmp::Condition, and every B::from(MapObject) against an LDtk file whose
// entities carry the fields the header documents.
//
// Like tests/behaviors_test.cpp: no window, input through the fake devices,
// and time a number the test passes. A map is parsed from text written here
// ('#' a wall), so the walls are where the test says.
// ===========================================================================

#include <doctest.h>

#include "../src/rmp/assets/animation_internal.h"
#include "../src/rmp/dialogue/dialogue_internal.h"
#include "../src/rmp/dialogue/yarn.h"
#include "../src/rmp/behavior/behavior_internal.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/tilemap/tilemap_internal.h"

#include <rmp/assets.h>
#include <rmp/behavior.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/tilemap.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#if defined(__linux__) && defined(RMP_SANITIZE_ADDRESS)
namespace {

// A difference on this thread excludes fixture setup, doctest and audio threads.
thread_local std::size_t allocation_calls = 0;

template <class Work> std::size_t count_allocations(Work work) {
    const std::size_t before = allocation_calls;
    work();
    return allocation_calls - before;
}

} // namespace

// ASan calls this even during startup. The name and pointer are its C ABI.
// NOLINTNEXTLINE(bugprone-reserved-identifier,readability-identifier-naming,custom-rmp-raw-pointer): ASan's allocation hook.
extern "C" void __sanitizer_malloc_hook(const volatile void * /*ptr*/,
                                        std::size_t /*size*/) {
    ++allocation_calls;
}
#endif

namespace {

using rmp::behavior::AnimationRule;
using rmp::behavior::Animator;
using rmp::behavior::Area;
using rmp::behavior::Chase;
using rmp::behavior::Collectible;
using rmp::behavior::Draggable;
using rmp::behavior::Face;
using rmp::behavior::Health;
using rmp::behavior::Hitbox;
using rmp::behavior::kinds;
using rmp::behavior::Lifespan;
using rmp::behavior::Orbit;
using rmp::behavior::Pathfind;
using rmp::behavior::Patrol;
using rmp::behavior::Projectile;
using rmp::behavior::Shooter;
using rmp::behavior::State;
using rmp::behavior::StateMachine;
using rmp::behavior::Talker;
using rmp::behavior::Transition;

class World : public rmp::Scene {
public:
    ~World() override { rmp::objects::detail::release_scene(*this); }
};

struct {
    rmp::input::detail::DeviceState devices;
} fake;

void fake_sample(rmp::input::detail::DeviceState &out) { out = fake.devices; }

struct Fixture {
    Fixture() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
        rmp::objects::detail::reset_pointer_for_tests();
        rmp::input::detail::reset();
        fake.devices = rmp::input::detail::DeviceState{};
        rmp::input::detail::set_sample_provider(fake_sample);
        rmp::detail::reset_reports_for_tests();
    }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;
    Fixture(Fixture &&) = delete;
    Fixture &operator=(Fixture &&) = delete;
    ~Fixture() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
        rmp::input::detail::reset();
        fake.devices = rmp::input::detail::DeviceState{};
        rmp::detail::release_all();
    }
};

constexpr float STEP = 1.0f / 60;

// A whole frame of a scene, the way the scene stack drives it.
void frame(const rmp::Scene &scene, float delta = STEP) {
    rmp::input::detail::begin_frame();
    rmp::objects::detail::update(scene, delta);
    rmp::objects::detail::collide(scene);
    rmp::objects::detail::collect();
}

void frames(const rmp::Scene &scene, int n, float delta = STEP) {
    for (int i = 0; i < n; ++i) frame(scene, delta);
}

rmp::Object &box(World &world, Vector2 at, Vector2 size) {
    return world.spawn({ .position = at, .shape = rmp::rect(size) });
}

// A Tiled map of 16-unit cells, one row a string: '#' is a solid cell.
std::string tiled(const std::vector<std::string> &rows) {
    const std::size_t h = rows.size();
    const std::size_t w = rows[0].size();
    std::string data;
    for (const std::string &row : rows) {
        for (const char c : row) {
            if (!data.empty()) data += ',';
            data += c == '#' ? "1" : "0";
        }
    }
    const std::string hs = std::to_string(h);
    const std::string ws = std::to_string(w);
    return R"({"compressionlevel":-1,"height":)" + hs + R"(,"width":)" + ws +
        R"(,"infinite":false,"layers":[{"class":"solid","data":[)" + data +
        R"(],"height":)" + hs + R"(,"width":)" + ws +
        R"(,"id":1,"name":"walls","opacity":1,"type":"tilelayer","visible":true,"x":0,"y":0}],)"
        R"("nextlayerid":2,"nextobjectid":1,"orientation":"orthogonal","renderorder":"right-down",)"
        R"("tiledversion":"1.5.0","tileheight":16,"tilewidth":16,"type":"map","version":"1.5",)"
        R"("tilesets":[{"columns":1,"firstgid":1,"image":"none.png","imageheight":16,)"
        R"("imagewidth":16,"margin":0,"name":"t","spacing":0,"tilecount":1,"tileheight":16,)"
        R"("tilewidth":16}]})";
}

void give_map(rmp::Tilemap &map, const std::vector<std::string> &rows) {
    const std::string text = tiled(rows);
    rmp::tilemap::detail::Access::adopt(
        map,
        rmp::tilemap::detail::parse_map(text.data(), static_cast<int>(text.size()),
                                        "test.json", ""));
    REQUIRE(map.valid());
}

// The centre of a cell of those maps.
Vector2 cell(int column, int row) {
    return Vector2{ static_cast<float>(column) * 16 + 8,
                    static_cast<float>(row) * 16 + 8 };
}

float distance(Vector2 a, Vector2 b) { return std::hypot(a.x - b.x, a.y - b.y); }

rmp::SpriteSheet sheet_with(const std::vector<std::string> &names) {
    rmp::SheetData data{};
    data.width = 16;
    data.height = 16;
    data.frames.resize(1);
    data.frames[0].seconds = 0.1f;
    data.tags.resize(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) data.tags[i].name = names[i];
    rmp::SpriteSheet sheet{ rmp::detail::adopt(rmp::detail::ResourceKind::SHEET,
                                               std::move(data)) };
    REQUIRE(sheet.valid());
    return sheet;
}

// A behavior that counts its hooks.
struct Counter {
    int updates = 0;
    int lates = 0;
    int draws = 0;
    int hits = 0;
    int ends = 0;
    void _update(rmp::Object &self, float delta) {
        (void)self;
        (void)delta;
        ++updates;
    }
    void _late_update(rmp::Object &self, float delta) {
        (void)self;
        (void)delta;
        ++lates;
    }
    void _draw(rmp::Object &self) {
        (void)self;
        ++draws;
    }
    void _collision(rmp::Object &self, rmp::Object &other) {
        (void)self;
        (void)other;
        ++hits;
    }
    void _end(rmp::Object &self) {
        (void)self;
        ++ends;
    }
};

struct Other {
    int updates = 0;
    void _update(rmp::Object &self, float delta) {
        (void)self;
        (void)delta;
        ++updates;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// enable<B>() and Condition
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "enable<B>(false) stops every hook but _end, and keeps the state") {
    World world;
    rmp::Object &a = box(world, { 0, 0 }, { 10, 10 });
    box(world, { 2, 0 }, { 10, 10 });
    a.add<Counter>();
    CHECK(a.enabled<Counter>());
    frame(world);
    rmp::objects::detail::draw_behaviors(a);
    const Counter seen = *a.get<Counter>();
    CHECK(seen.updates == 1);
    CHECK(seen.lates == 1);
    CHECK(seen.draws == 1);
    CHECK(seen.hits == 1);

    a.enable<Counter>(false);
    CHECK_FALSE(a.enabled<Counter>());
    CHECK(a.has<Counter>());
    frames(world, 3);
    rmp::objects::detail::draw_behaviors(a);
    CHECK(a.get<Counter>()->updates == 1);
    CHECK(a.get<Counter>()->lates == 1);
    CHECK(a.get<Counter>()->draws == 1);
    CHECK(a.get<Counter>()->hits == 1);

    a.enable<Counter>();
    frame(world);
    CHECK(a.get<Counter>()->updates == 2);

    a.enable<Counter>(false);
    a.remove<Counter>(); // _end still runs: it is the end of its life
    CHECK_FALSE(a.has<Counter>());
}

TEST_CASE_FIXTURE(Fixture,
                  "enable<B>() of a behavior the object has not got does nothing") {
    World world;
    rmp::Object &a = box(world, { 0, 0 }, { 10, 10 });
    a.enable<Counter>(false);
    CHECK_FALSE(a.enabled<Counter>());
    a.add<Other>();
    a.enable<Counter>(true);
    CHECK_FALSE(a.enabled<Counter>());
    CHECK(a.enabled<Other>());
    // Paused, then added again: the new one runs.
    a.enable<Other>(false);
    a.add<Other>();
    CHECK(a.enabled<Other>());
    rmp::Object loose;
    loose.enable<Other>(false);
    CHECK_FALSE(loose.enabled<Other>());
}

TEST_CASE("a Condition answers its function, and an empty one false") {
    const rmp::Condition<int> empty;
    CHECK_FALSE(static_cast<bool>(empty));
    CHECK_FALSE(empty(3));
    rmp::Condition<int> odd = [](int n) { return n % 2 != 0; };
    CHECK(static_cast<bool>(odd));
    CHECK(odd(3));
    CHECK_FALSE(odd(4));
    rmp::Condition<int> moved = std::move(odd);
    CHECK(moved(5));
    // What a move leaves: nothing.
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move): what a move leaves
    CHECK_FALSE(static_cast<bool>(odd));
    rmp::Condition<int> again;
    again = std::move(moved);
    CHECK(again(7));
    // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move): what a move leaves
    CHECK_FALSE(moved(7));
}

// ---------------------------------------------------------------------------
// Area
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "Area: enter, stay, inside, outside and exit, in order") {
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 100, 100 });
    std::vector<std::string> said;
    zone.add<Area>({
        .on_enter = [&](rmp::Object &, rmp::Object &) { said.emplace_back("enter"); },
        .on_stay = [&](rmp::Object &, rmp::Object &) { said.emplace_back("stay"); },
        .on_exit = [&](rmp::Object &, rmp::Object &) { said.emplace_back("exit"); },
        .on_inside = [&](rmp::Object &, rmp::Object &) { said.emplace_back("inside"); },
        .on_outside = [&](rmp::Object &, rmp::Object &) { said.emplace_back("outside"); },
    });
    rmp::Object &mover = box(world, { 200, 0 }, { 10, 10 });

    frame(world);
    CHECK(said.empty());
    mover.position = { 52, 0 }; // half in
    frame(world);
    CHECK(said == std::vector<std::string>{ "enter" });
    mover.position = { 0, 0 };
    frame(world);
    CHECK(said == std::vector<std::string>{ "enter", "stay", "inside" });
    frame(world);
    CHECK(zone.get<Area>()->contains(mover));
    CHECK(zone.get<Area>()->overlapping().size() == 1);
    said.clear();
    mover.position = { 52, 0 };
    frame(world);
    CHECK(said == std::vector<std::string>{ "stay", "outside" });
    said.clear();
    mover.position = { 300, 0 };
    frame(world);
    CHECK(said.empty());
    frame(world);
    CHECK(said == std::vector<std::string>{ "exit" });
    CHECK(zone.get<Area>()->overlapping().empty());
}

TEST_CASE_FIXTURE(Fixture,
                  "Area: a jump from wholly inside to gone is outside, then exit") {
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 100, 100 });
    std::vector<std::string> said;
    zone.add<Area>({
        .on_exit = [&](rmp::Object &, rmp::Object &) { said.emplace_back("exit"); },
        .on_inside = [&](rmp::Object &, rmp::Object &) { said.emplace_back("inside"); },
        .on_outside = [&](rmp::Object &, rmp::Object &) { said.emplace_back("outside"); },
    });
    rmp::Object &mover = box(world, { 0, 0 }, { 10, 10 });
    frame(world);
    CHECK(said == std::vector<std::string>{ "inside" });
    mover.position = { 500, 500 };
    frames(world, 2);
    CHECK(said == std::vector<std::string>{ "inside", "outside", "exit" });
}

TEST_CASE_FIXTURE(Fixture, "Area: the last pass is what a frame starts with") {
    // Issue #89: Scene::_update() runs before every object, and it read the
    // pass before last -- a door lit by on_enter still refused the player who
    // had just come in. What a frame starts with is the last pass that ended;
    // the callbacks keep their frames.
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 40, 40 });
    int enters = 0;
    int exits = 0;
    zone.add<Area>({ .on_enter = [&](rmp::Object &, rmp::Object &) { ++enters; },
                     .on_exit = [&](rmp::Object &, rmp::Object &) { ++exits; } });
    rmp::Object &visitor = box(world, { 0, 0 }, { 10, 10 });
    const auto area = [&zone] { return zone.get<Area>(); };

    frame(world); // the first pass sees it
    REQUIRE(enters == 1);
    // Where Scene::_update() runs: before the objects of the next frame.
    CHECK(area()->contains(visitor));
    CHECK(area()->overlapping().size() == 1);

    visitor.position = { 300, 0 };
    frame(world); // the pass that no longer sees it
    CHECK_FALSE(area()->contains(visitor));
    CHECK(area()->overlapping().empty());
    CHECK(exits == 0); // on_exit is the frame after, as it always was
    frame(world);
    CHECK(exits == 1);
    CHECK(enters == 1);

    SUBCASE("and a paused area keeps what it knew, frame after frame") {
        visitor.position = { 0, 0 };
        frame(world);
        REQUIRE(area()->contains(visitor));
        zone.enable<Area>(false);
        visitor.position = { 300, 0 };
        for (int i = 0; i < 3; ++i) {
            frame(world);
            CHECK(area()->contains(visitor));
        }
        zone.enable<Area>(true);
        frames(world, 2);
        CHECK_FALSE(area()->contains(visitor));
        CHECK(exits == 2);
    }
}

TEST_CASE_FIXTURE(Fixture, "Area: an object destroyed inside leaves with nothing said") {
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 100, 100 });
    int exits = 0;
    zone.add<Area>({ .on_exit = [&](rmp::Object &, rmp::Object &) { ++exits; } });
    rmp::Object &mover = box(world, { 0, 0 }, { 10, 10 });
    frames(world, 2);
    REQUIRE(zone.get<Area>()->overlapping().size() == 1);
    mover.destroy();
    frames(world, 3);
    CHECK(exits == 0);
    CHECK(zone.get<Area>()->overlapping().empty());
}

TEST_CASE_FIXTURE(Fixture, "Area: a disc holds what is in the disc, not in its box") {
    // Issue #148. The box around a disc of 10 has corners 14 away: a coin there was
    // wholly inside an area it only just touched.
    for (const float x : { -1.0f, 1.0f }) {
        for (const float y : { -1.0f, 1.0f }) {
            for (const bool round : { true, false }) {
                CAPTURE(x);
                CAPTURE(y);
                CAPTURE(round);
                World world;
                rmp::Object &zone = world.spawn({ .shape = rmp::circle(10) });
                int inside = 0;
                int outside = 0;
                zone.add<Area>(
                    { .on_inside = [&](rmp::Object &, rmp::Object &) { ++inside; },
                      .on_outside = [&](rmp::Object &, rmp::Object &) { ++outside; } });
                rmp::Object &coin = world.spawn(
                    { .position = { x * 7, y * 7 },
                      .shape = round ? rmp::circle(1) : rmp::rect({ 2, 2 }) });
                frame(world);
                CHECK(zone.get<Area>()->contains(coin));
                CHECK(inside == 0); // 9.9 out, and it is 1 wide
                coin.position = { x * 6, y * 6 };
                frame(world);
                CHECK(inside == 1); // 8.5 and 1
                coin.position = { x * 6.5f, y * 6.5f }; // 9.2: the disc's edge is in it
                frame(world);
                CHECK(outside == 1);
                // As big as it goes, in the middle.
                coin.position = { 0, 0 };
                coin.shape = round ? rmp::circle(10) : rmp::rect({ 14, 14 });
                frame(world);
                CHECK(inside == 2);
                coin.shape = round ? rmp::circle(10.1f) : rmp::rect({ 14.2f, 14.2f });
                frame(world);
                CHECK(outside == 2);
            }
        }
    }
    // A disc in a box is its box's, as it was; and so is what is scaled, or beside
    // its object.
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 20, 20 });
    int inside = 0;
    zone.add<Area>({ .on_inside = [&](rmp::Object &, rmp::Object &) { ++inside; } });
    rmp::Object &ball = world.spawn({ .position = { 9, 9 }, .shape = rmp::circle(1) });
    frame(world);
    CHECK(inside == 1);
    ball.destroy();
    zone.shape = rmp::circle(5);
    zone.shape.offset = { 100, 0 };
    zone.scale = { 2, 2 };
    const Rectangle at = zone.world_collider();
    const Vector2 middle{ at.x + at.width / 2, at.y + at.height / 2 };
    rmp::Object &dot = world.spawn(
        { .position = { middle.x + 6, middle.y + 6 }, .shape = rmp::circle(1) });
    frame(world);
    CHECK(inside == 2);
    dot.position = { middle.x + 7, middle.y + 7 };
    frame(world);
    CHECK(inside == 2);
    dot.position = { middle.x + 6, middle.y - 6 };
    frame(world);
    CHECK(inside == 3);
}

TEST_CASE_FIXTURE(Fixture, "Area: inside is within each of its four sides") {
    struct Row {
        Vector2 at;
        bool inside;
    };
    const std::vector<Row> rows{ { { 0, 0 }, true },     { { 45, 45 }, true },
                                 { { -45, -45 }, true }, { { 46, 0 }, false },
                                 { { -46, 0 }, false },  { { 0, 46 }, false },
                                 { { 0, -46 }, false },  { { 46, 46 }, false } };
    for (const auto &row : rows) {
        CAPTURE(row.at.x);
        CAPTURE(row.at.y);
        World world;
        rmp::Object &zone = box(world, { 0, 0 }, { 100, 100 });
        int inside = 0;
        zone.add<Area>({ .on_inside = [&](rmp::Object &, rmp::Object &) { ++inside; } });
        box(world, row.at, { 10, 10 });
        frame(world);
        CHECK(inside == (row.inside ? 1 : 0));
    }
}

TEST_CASE_FIXTURE(Fixture, "Area: whoever ends one of the two is told nothing more") {
    for (const bool itself : { false, true }) {
        CAPTURE(itself);
        std::vector<std::string> said;
        const auto ends = [&](rmp::Object &self, rmp::Object &other) {
            (itself ? self : other).destroy();
        };
        World world;
        rmp::Object &zone = box(world, { 0, 0 }, { 100, 100 });
        zone.add<Area>({
            .on_enter =
                [&](rmp::Object &self, rmp::Object &other) {
                    said.emplace_back("enter");
                    ends(self, other);
                },
            .on_inside = [&](rmp::Object &,
                             rmp::Object &) { said.emplace_back("inside"); },
        });
        box(world, { 0, 0 }, { 10, 10 });
        frame(world);
        CHECK(said == std::vector<std::string>{ "enter" });

        // While it stays: neither that it is inside now, nor that it no longer is.
        for (const float to : { 0.0f, 52.0f }) {
            CAPTURE(to);
            said.clear();
            rmp::Object &other_zone = box(world, { 0, 500 }, { 100, 100 });
            other_zone.add<Area>({
                .on_stay =
                    [&](rmp::Object &self, rmp::Object &other) {
                        said.emplace_back("stay");
                        ends(self, other);
                    },
                .on_inside = [&](rmp::Object &,
                                 rmp::Object &) { said.emplace_back("inside"); },
                .on_outside = [&](rmp::Object &,
                                  rmp::Object &) { said.emplace_back("outside"); },
            });
            rmp::Object &mover = box(world, { 52 - to, 500 }, { 10, 10 });
            frame(world);
            said.clear();
            const rmp::Handle<> zone_left = other_zone.handle<>();
            const rmp::Handle<> mover_left = mover.handle<>();
            mover.position.x = to;
            frame(world);
            CHECK(said == std::vector<std::string>{ "stay" });
            CHECK(static_cast<bool>(zone_left) == !itself);
            CHECK(static_cast<bool>(mover_left) == itself);
            if (itself) {
                mover.destroy();
            } else {
                other_zone.destroy();
            }
            frame(world);
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "Area: it sees only what its object collides with") {
    World world;
    rmp::Object &zone = box(world, { 0, 0 }, { 100, 100 });
    zone.collision_layer = 0;
    zone.collision_mask = 2;
    int enters = 0;
    zone.add<Area>({ .on_enter = [&](rmp::Object &, rmp::Object &) { ++enters; } });
    rmp::Object &a = box(world, { 0, 0 }, { 10, 10 });
    a.collision_layer = 1;
    rmp::Object &b = box(world, { 10, 0 }, { 10, 10 });
    b.collision_layer = 2;
    frame(world);
    CHECK(enters == 1);
}

// ---------------------------------------------------------------------------
// Hitbox, and Health not counting it twice
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(
    Fixture, "Hitbox: one touch costs damage once, though the Health is hurt_by it") {
    World world;
    rmp::Object &spike = box(world, { 0, 0 }, { 10, 10 });
    spike.collision_layer = 4;
    int hit = 0;
    spike.add<Hitbox>(
        { .damage = 2, .on_hit = [&](rmp::Object &, rmp::Object &) { ++hit; } });
    rmp::Object &player = box(world, { 4, 0 }, { 10, 10 });
    player.add<Health>(
        { .hp = 10, .invulnerable_for = 1, .hurt_by = 4, .damage_on_hit = 5 });
    frame(world);
    CHECK(player.get<Health>()->hp == 8);
    CHECK(hit == 1);
    frame(world); // invulnerable: nothing lands, nothing is said
    CHECK(player.get<Health>()->hp == 8);
    CHECK(hit == 1);
}

TEST_CASE_FIXTURE(Fixture,
                  "Hitbox: a bullet that dies of its hit has decided what it cost") {
    // Issue #131. The bullet was gone when the Health was asked, and with it its
    // Hitbox: `hurt_by` charged the touch again -- or not, by who was spawned first.
    for (const bool bullet_first : { true, false }) {
        for (const float invulnerable : { 0.0f, 1.0f }) {
            CAPTURE(bullet_first);
            CAPTURE(invulnerable);
            World world;
            const auto shoot = [&] {
                rmp::Object &bullet = box(world, { 0, 0 }, { 4, 4 });
                bullet.collision_layer = 4;
                bullet.add<Hitbox>({ .damage = 2, .destroy_on_hit = true });
                bullet.add<Projectile>({ .speed = 0 });
            };
            if (bullet_first) shoot();
            rmp::Object &player = box(world, { 2, 0 }, { 10, 10 });
            const auto &health = player.add<Health>({ .hp = 10,
                                                      .invulnerable_for = invulnerable,
                                                      .hurt_by = 4,
                                                      .damage_on_hit = 5 });
            if (!bullet_first) shoot();
            frame(world);
            CHECK(health.hp == 8);
            CHECK(world.object_count() == 1);
        }
    }
    // One that never had a Hitbox is contact, and it costs what contact costs --
    // dead of it or not.
    for (const bool bullet_first : { true, false }) {
        CAPTURE(bullet_first);
        World world;
        const auto shoot = [&] {
            rmp::Object &bullet = box(world, { 0, 0 }, { 4, 4 });
            bullet.collision_layer = 4;
            bullet.add<Projectile>({ .speed = 0 });
        };
        if (bullet_first) shoot();
        rmp::Object &player = box(world, { 2, 0 }, { 10, 10 });
        const auto &health = player.add<Health>(
            { .hp = 10, .invulnerable_for = 0, .hurt_by = 4, .damage_on_hit = 5 });
        if (!bullet_first) shoot();
        frame(world);
        CHECK(health.hp == 5);
    }
    // And with somebody else in between: the one bullet over two of them.
    for (const bool bullet_first : { true, false }) {
        CAPTURE(bullet_first);
        World world;
        const auto shoot = [&] {
            rmp::Object &bullet = box(world, { 0, 0 }, { 4, 4 });
            bullet.collision_layer = 4;
            bullet.add<Hitbox>({ .damage = 2, .destroy_on_hit = true });
        };
        if (bullet_first) shoot();
        rmp::Object &one = box(world, { 2, 0 }, { 10, 10 });
        one.collision_mask = 4;
        one.add<Health>({ .hp = 10, .invulnerable_for = 0, .hurt_by = 4 });
        rmp::Object &two = box(world, { -2, 0 }, { 10, 10 });
        two.collision_mask = 4;
        two.add<Health>({ .hp = 10, .invulnerable_for = 0, .hurt_by = 4 });
        if (!bullet_first) shoot();
        frame(world);
        // One of the two, whichever it met first, and nothing for the other.
        CHECK(one.get<Health>()->hp + two.get<Health>()->hp == 18);
    }
}

TEST_CASE_FIXTURE(Fixture,
                  "Hitbox: knockback pushes away from it; hits picks the layers") {
    World world;
    rmp::Object &sword = box(world, { 0, 0 }, { 10, 10 });
    sword.add<Hitbox>({ .damage = 1, .hits = 2, .knockback = 100 });
    rmp::Object &enemy = box(world, { 6, 0 }, { 10, 10 });
    enemy.collision_layer = 2;
    enemy.add<Health>({ .hp = 3, .invulnerable_for = 0 });
    rmp::Object &ally = box(world, { -6, 0 }, { 10, 10 });
    ally.collision_layer = 1;
    ally.add<Health>({ .hp = 3, .invulnerable_for = 0 });
    frame(world);
    CHECK(enemy.get<Health>()->hp == 2);
    CHECK(enemy.velocity.x > 0);
    CHECK(ally.get<Health>()->hp == 3);
}

TEST_CASE_FIXTURE(
    Fixture, "Hitbox: struck from its own centre, away is where it was going, or up") {
    struct Row {
        Vector2 target; // from the sword's centre, when they meet
        Vector2 velocity; // the sword's
        Vector2 pushed; // which way the target goes
    };
    const std::vector<Row> rows{
        { { 3, 0 }, { 0, 0 }, { 100, 0 } }, // beside it
        { { 0, 3 }, { 0, 0 }, { 0, 100 } }, // straight under it
        { { 0, 0 }, { 64, 0 }, { 100, 0 } }, // on it: the way it was going, across
        { { 0, 0 }, { 0, 64 }, { 0, 100 } }, // and down
        { { 0, 0 }, { 0, 0 }, { 0, -100 } }, // and going nowhere, up
    };
    for (const auto &row : rows) {
        CAPTURE(row.target.x);
        CAPTURE(row.target.y);
        CAPTURE(row.velocity.x);
        CAPTURE(row.velocity.y);
        World world;
        constexpr float DELTA = 1.0f / 64; // a pixel a frame, exactly
        rmp::Object &sword =
            box(world, { -row.velocity.x * DELTA, -row.velocity.y * DELTA }, { 10, 10 });
        sword.velocity = row.velocity;
        sword.add<Hitbox>({ .knockback = 100 });
        rmp::Object &enemy = box(world, row.target, { 10, 10 });
        enemy.add<Health>({ .hp = 3, .invulnerable_for = 0 });
        frame(world, DELTA);
        CHECK(enemy.get<Health>()->hp == 2);
        CHECK(enemy.velocity.x == doctest::Approx(row.pushed.x));
        CHECK(enemy.velocity.y == doctest::Approx(row.pushed.y));
    }
}

TEST_CASE_FIXTURE(Fixture, "Hitbox: a knockback without end hurts and pushes nobody") {
    World world;
    rmp::Object &sword = box(world, { 0, 0 }, { 10, 10 });
    sword.add<Hitbox>({ .knockback = std::numeric_limits<float>::infinity() });
    rmp::Object &enemy = box(world, { 4, 0 }, { 10, 10 });
    enemy.add<Health>({ .hp = 3, .invulnerable_for = 0 });
    frame(world);
    CHECK(enemy.get<Health>()->hp == 2);
    CHECK(enemy.velocity.x == 0);
    CHECK(enemy.velocity.y == 0);
}

TEST_CASE_FIXTURE(Fixture,
                  "Hitbox: destroy_on_hit, and its on_hit had destroyed it already") {
    World world;
    rmp::Object &bullet = box(world, { 0, 0 }, { 4, 4 });
    int hits = 0;
    bullet.add<Hitbox>(
        { .destroy_on_hit = true, .on_hit = [&](rmp::Object &self, rmp::Object &) {
             ++hits;
             self.destroy();
         } });
    rmp::Object &target = box(world, { 2, 0 }, { 10, 10 });
    target.add<Health>({ .hp = 5, .invulnerable_for = 0 });
    const rmp::Handle<> left = bullet.handle<>();
    frames(world, 3);
    CHECK_FALSE(left);
    CHECK(hits == 1);
    CHECK(target.get<Health>()->hp == 4);
}

TEST_CASE_FIXTURE(Fixture, "Hitbox: once_per_target and destroy_on_hit") {
    World world;
    rmp::Object &swing = box(world, { 0, 0 }, { 10, 10 });
    swing.add<Hitbox>({ .once_per_target = true });
    rmp::Object &enemy = box(world, { 4, 0 }, { 10, 10 });
    enemy.add<Health>({ .hp = 5, .invulnerable_for = 0 });
    frames(world, 4);
    CHECK(enemy.get<Health>()->hp == 4);
    CHECK(swing.get<Hitbox>()->ours.struck.size() == 1);
    enemy.destroy();
    frames(world, 2);
    CHECK(swing.get<Hitbox>()->ours.struck.empty());

    rmp::Object &bullet = box(world, { 100, 0 }, { 4, 4 });
    bullet.add<Hitbox>({ .destroy_on_hit = true });
    rmp::Object &target = box(world, { 102, 0 }, { 10, 10 });
    target.add<Health>({ .hp = 5 });
    const rmp::Handle<> bullet_left = bullet.handle<>();
    frame(world);
    CHECK_FALSE(bullet_left); // gone, and freed: asked through its handle
    // Nothing with a Health: a Hitbox does nothing at all.
    rmp::Object &blade = box(world, { 200, 0 }, { 4, 4 });
    blade.add<Hitbox>({ .destroy_on_hit = true });
    box(world, { 201, 0 }, { 10, 10 });
    frame(world);
    CHECK(blade.alive());
}

// ---------------------------------------------------------------------------
// Collectible
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "Collectible: picked up once, stops colliding, vanishes, goes") {
    World world;
    rmp::Object &coin = box(world, { 0, 0 }, { 8, 8 });
    int collected = 0;
    coin.add<Collectible>(
        { .collected_by = 2,
          .vanish_seconds = 0.5f,
          .on_collect = [&](rmp::Object &, rmp::Object &) { ++collected; } });
    rmp::Object &other = box(world, { 2, 0 }, { 8, 8 });
    other.collision_layer = 1;
    frame(world);
    CHECK(collected == 0);
    rmp::Object &player = box(world, { -2, 0 }, { 8, 8 });
    player.collision_layer = 2;
    player.collision_mask = 3;
    frame(world);
    CHECK(collected == 1);
    CHECK(coin.get<Collectible>()->collected());
    CHECK(coin.collision_layer == 0);
    CHECK(coin.collision_mask == 0);
    frames(world, 10);
    CHECK(collected == 1);
    CHECK(coin.alive());
    CHECK(coin.scale.x > 1);
    CHECK(coin.shape.color.a < 255);
    const rmp::Handle<> coin_left = coin.handle<>();
    frames(world, 30);
    CHECK_FALSE(coin_left);
}

TEST_CASE_FIXTURE(Fixture,
                  "Collectible: a magnet pulls it to the nearest collector in reach") {
    World world;
    rmp::Object &coin = box(world, { 0, 0 }, { 8, 8 });
    coin.add<Collectible>(
        { .collected_by = 2, .magnet = 50, .magnet_speed = 100, .vanish_seconds = 0 });
    rmp::Object &far = box(world, { 200, 0 }, { 8, 8 });
    far.collision_layer = 2;
    frame(world);
    CHECK(coin.velocity.x == 0);
    rmp::Object &near = box(world, { 0, 40 }, { 8, 8 });
    near.collision_layer = 2;
    frame(world);
    CHECK(coin.velocity.y == doctest::Approx(100));
    near.position = { 0, 400 };
    frame(world);
    CHECK(coin.velocity.y == 0);
    near.position = { 0, 30 };
    const rmp::Handle<> coin_left = coin.handle<>();
    frames(world, 30);
    CHECK_FALSE(coin_left); // flew to it, and was picked up at once
}

TEST_CASE_FIXTURE(Fixture,
                  "Collectible: solid, or kept in its bounds, it is drawn in the same") {
    // The plain ones share a list of collectors from one to the next, and these two do not.
    World world;
    box(world, { 0, 0 }, { 8, 8 }).collision_layer = 2;
    std::vector<rmp::Handle<>> coins;
    for (int i = 0; i < 6; ++i) {
        rmp::Object &coin = box(world, { 40, 0 }, { 4, 4 });
        coin.collision_layer = 0;
        coin.collision_mask = 0;
        if (i % 3 == 1) coin.solid = true;
        if (i % 3 == 2) {
            coin.edges = rmp::Edge::CLAMP;
            coin.bounds = { -500, -500, 1000, 1000 };
        }
        coin.add<Collectible>({ .collected_by = 2, .magnet = 80, .magnet_speed = 100 });
        coins.push_back(coin.handle<>());
    }
    rmp::objects::detail::update(world, STEP);
    for (const rmp::Handle<> &coin : coins) {
        REQUIRE(coin);
        CHECK(coin->velocity.x == doctest::Approx(-100));
        CHECK(coin->velocity.y == doctest::Approx(0));
    }
}

TEST_CASE_FIXTURE(Fixture, "Collectible: ties and changes between magnet updates") {
    World world;
    rmp::Object &coin = world.spawn({});
    coin.add<Collectible>({ .collected_by = 1, .magnet = 50, .magnet_speed = 100 });
    rmp::Object &left = world.spawn({ .position = { -50, 0 } });
    rmp::Object &right = world.spawn({ .position = { 50, 0 } });
    rmp::objects::detail::update_behaviors(coin, STEP);
    CHECK(coin.velocity.x == doctest::Approx(100));

    right.collision_layer = 2;
    rmp::objects::detail::update_behaviors(coin, STEP);
    CHECK(coin.velocity.x == doctest::Approx(-100));
    left.position.x = -51;
    rmp::objects::detail::update_behaviors(coin, STEP);
    CHECK(coin.velocity.x == 0);

    right.collision_layer = 1;
    right.destroy();
    rmp::objects::detail::update_behaviors(coin, STEP);
    CHECK(coin.velocity.x == 0);
}

#if defined(RMP_TEST_SCENE_WALKS) && defined(__cpp_rtti)
TEST_CASE_FIXTURE(Fixture, "Collectible: full scene walks stay bounded as pickups grow") {
    namespace objects = rmp::objects::detail;
    World world;
    world.spawn({ .position = { 30, 0 } }).collision_layer = 2;
    const auto start = objects::scene_walks_for_tests();
    CHECK(objects::live_objects(world).size() == 1);
    REQUIRE(objects::scene_walks_for_tests() - start == 1);

    for (int batch = 0; batch < 2; ++batch) {
        for (int i = 0; i < 100; ++i) {
            world.spawn().add<Collectible>({ .collected_by = 2, .magnet = 50 });
        }
        // Synchronize diagnostic state left by a previous test before measuring.
        objects::update(world, 0);
        const auto before = objects::scene_walks_for_tests();
        objects::update(world, STEP);
        // One initial query and one group build, independent of pickup count.
        CHECK(objects::scene_walks_for_tests() - before <= 2);
        CHECK(objects::live_objects(world).back()->velocity.x > 0);
    }
}
#endif

#if defined(__linux__) && defined(RMP_SANITIZE_ADDRESS)
TEST_CASE_FIXTURE(Fixture, "Collectible: no allocation per magnet after warm-up") {
    World world;
    world.spawn({ .position = { 30, 0 } }).collision_layer = 2;
    for (int i = 0; i < 100; ++i) {
        world.spawn().add<Collectible>({ .collected_by = 2, .magnet = 50 });
    }
    const auto tick = [&] { rmp::objects::detail::update(world, STEP); };
    tick();
    // A snapshot really allocates. A disconnected hook must fail this test.
    const auto control =
        count_allocations([&] { (void)rmp::objects::detail::live_objects(world); });
    REQUIRE(control > 0);
    const auto calls = count_allocations(tick);
    CHECK(calls == 0);
    CHECK(rmp::objects::detail::live_objects(world).back()->velocity.x > 0);
}

TEST_CASE_FIXTURE(Fixture, "Animator: keeping a long tag does not allocate") {
    World world;
    rmp::Object &hero = world.spawn();
    const std::string idle(128, 'a');
    hero.sprite.sheet = sheet_with({ idle });
    hero.add<Animator>({ .idle = idle });
    const auto tick = [&] { rmp::objects::detail::late_update_behaviors(hero, STEP); };
    tick();
    const auto control =
        count_allocations([&] { (void)rmp::objects::detail::live_objects(world); });
    REQUIRE(control > 0);
    const auto calls = count_allocations(tick);
    CHECK(calls == 0);
    CHECK(hero.get<Animator>()->playing() == idle);
}
#endif

TEST_CASE_FIXTURE(Fixture, "Collectible: plain pickups see changes made by game code") {
    World world;
    rmp::Object &player = world.spawn({ .position = { 30, 0 } });
    player.collision_layer = 2;
    const auto coin = [&]() -> rmp::Object & {
        rmp::Object &o = world.spawn();
        o.add<Collectible>({ .collected_by = 2, .magnet = 50, .magnet_speed = 60 });
        return o;
    };
    struct SwitchLayer {
        rmp::Object &target;
        void _update(rmp::Object & /*self*/, float /*delta*/) {
            target.collision_layer = 4;
        }
    };
    class Join : public rmp::Object {
    public:
        void _update(float /*delta*/) override { collision_layer = 2; }
    };
    coin();
    coin();
    const rmp::Object &before = coin();
    world.spawn().add<SwitchLayer>({ player });
    coin();
    const rmp::Object &missing = coin();
    world.spawn<Join>({ .position = { -30, 0 } });
    coin();
    const rmp::Object &after = coin();
    rmp::objects::detail::update(world, STEP);
    CHECK(before.velocity.x == doctest::Approx(60));
    CHECK(missing.velocity.x == 0);
    CHECK(after.velocity.x == doctest::Approx(-60));
}

TEST_CASE_FIXTURE(Fixture, "Collectible: an intervening report can change layers") {
    World world;
    rmp::Object &player = world.spawn({ .position = { 30, 0 } });
    player.collision_layer = 2;
    for (int i = 0; i < 3; ++i) {
        world.spawn().add<Collectible>({ .collected_by = 2, .magnet = 50 });
    }
    rmp::Object &coin = world.spawn();
    coin.add<Collectible>({ .collected_by = 2,
                            .magnet = 50,
                            .vanish_seconds = std::numeric_limits<float>::quiet_NaN() });
    rmp::detail::set_report_sink([&](std::string_view) {
        rmp::objects::detail::update_behaviors(coin, STEP);
        player.collision_layer = 0;
    });
    rmp::objects::detail::update(world, STEP);
    rmp::detail::set_report_sink({});
    CHECK(player.collision_layer == 0);
    CHECK(coin.velocity.x == 0);
}

// fills: src/rmp/scene/object.cpp <Ref<const Object>, 32>
TEST_CASE_FIXTURE(Fixture,
                  "Collectible: dense and extra masks still see the last target") {
    World world;
    for (int i = 0; i < 33; ++i) {
        world.spawn({ .position = { 90, 0 } }).collision_layer = 2;
    }
    world.spawn({ .position = { -20, 0 } }).collision_layer = 126;
    std::vector<rmp::Ref<rmp::Object>> coins;
    for (const unsigned layer : { 2u, 2u, 2u, 2u, 4u, 8u, 16u, 32u, 64u }) {
        rmp::Object &coin = world.spawn();
        coin.add<Collectible>(
            { .collected_by = layer, .magnet = 50, .magnet_speed = 60 });
        coins.emplace_back(coin);
    }
    rmp::objects::detail::update(world, STEP);
    for (const auto &coin : coins) CHECK(coin->velocity.x == doctest::Approx(-60));
}

TEST_CASE_FIXTURE(Fixture, "Collectible: cached members include self for later magnets") {
    World world;
    const auto coin = [&](float x) -> rmp::Object & {
        rmp::Object &o = world.spawn({ .position = { x, 0 } });
        o.add<Collectible>({ .collected_by = 1, .magnet = 50, .magnet_speed = 60 });
        return o;
    };
    coin(100);
    const rmp::Object &left = coin(-20.5f);
    const rmp::Object &centre = coin(0);
    coin(20);
    rmp::objects::detail::update(world, STEP);
    CHECK(left.position.x == doctest::Approx(-19.5f));
    CHECK(centre.velocity.x == doctest::Approx(-60));
}

// ---------------------------------------------------------------------------
// Shooter
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "Shooter: a volley spreads its bullets, and waits `every`") {
    World world;
    rmp::Object &gun = box(world, { 0, 0 }, { 10, 10 });
    gun.collision_layer = 1;
    gun.collision_mask = 1 | 2;
    std::vector<Vector2> shot;
    gun.add<Shooter>(
        { .every = 1,
          .direction = { 1, 0 },
          .speed = 100,
          .count = 3,
          .spread = 90,
          .on_shoot = [&](rmp::Scene &, Vector2, Vector2 v) { shot.push_back(v); } });
    const rmp::Ref<Shooter> s = gun.get<Shooter>();
    REQUIRE(s->fire(gun));
    REQUIRE(shot.size() == 3);
    CHECK(shot[0].x == doctest::Approx(100 * std::cos(std::numbers::pi_v<float> / 4)));
    CHECK(shot[0].y == doctest::Approx(-100 * std::sin(std::numbers::pi_v<float> / 4)));
    CHECK(shot[1].x == doctest::Approx(100));
    CHECK(shot[2].y == doctest::Approx(100 * std::sin(std::numbers::pi_v<float> / 4)));
    CHECK_FALSE(s->fire(gun)); // cooling down
    frames(world, 61);
    CHECK(s->fire(gun));
    CHECK(s->shots() == 2);
}

TEST_CASE_FIXTURE(Fixture,
                  "Shooter: all around, turned after each volley, and automatic") {
    World world;
    rmp::Object &boss = box(world, { 0, 0 }, { 10, 10 });
    std::vector<Vector2> shot;
    boss.add<Shooter>(
        { .automatic = true,
          .every = 0.5f,
          .direction = { 1, 0 },
          .speed = 10,
          .count = 4,
          .spread = 360,
          .rotate_per_shot = 45,
          .on_shoot = [&](rmp::Scene &, Vector2, Vector2 v) { shot.push_back(v); } });
    frame(world);
    REQUIRE(shot.size() == 4);
    CHECK(shot[1].y == doctest::Approx(10).epsilon(0.001));
    frames(world, 30);
    REQUIRE(shot.size() == 8);
    CHECK(shot[4].x == doctest::Approx(10 * std::cos(std::numbers::pi_v<float> / 4)));
    CHECK(boss.get<Shooter>()->shots() == 2);
}

TEST_CASE_FIXTURE(Fixture, "Shooter: the default bullet, aimed at a target, in range") {
    World world;
    rmp::Object &turret = box(world, { 0, 0 }, { 10, 10 });
    turret.collision_layer = 2;
    turret.collision_mask = 1 | 2;
    rmp::Object &player = box(world, { 0, 300 }, { 10, 10 });
    player.collision_layer = 1;
    player.add<Health>({ .hp = 3 });
    turret.add<Shooter>(
        { .automatic = true, .every = 10, .target = player.handle<>(), .range = 100 });
    frame(world);
    CHECK(turret.get<Shooter>()->shots() == 0); // out of range
    player.position = { 0, 80 };
    frame(world);
    REQUIRE(turret.get<Shooter>()->shots() == 1);
    const auto everyone = rmp::objects::detail::live_objects(world);
    const auto found = std::ranges::find_if(
        everyone, [](const auto &o) { return o->template has<Projectile>(); });
    REQUIRE(found != everyone.end());
    const rmp::Object &bullet = **found;
    CHECK(bullet.velocity.y > 0);
    CHECK(bullet.has<Lifespan>());
    CHECK(bullet.has<Hitbox>());
    CHECK(bullet.collision_layer == 0);
    CHECK(bullet.collision_mask == 1); // its mask, less its own layer
    frames(world, 30);
    CHECK(player.get<Health>()->hp == 2);
    player.destroy();
    frames(world, 2);
    turret.get<Shooter>()->ours.cooldown = 0;
    CHECK_FALSE(turret.get<Shooter>()->fire(turret)); // its target is gone
}

TEST_CASE_FIXTURE(Fixture, "Shooter: a target beside it, above it, and where it stands") {
    World world;
    rmp::Object &gun = box(world, { 0, 0 }, { 10, 10 });
    rmp::Object &target = box(world, { 0, 0 }, { 10, 10 });
    std::vector<Vector2> shot;
    gun.add<Shooter>(
        { .every = 0,
          .target = target.handle<>(),
          .speed = 100,
          .on_shoot = [&](rmp::Scene &, Vector2, Vector2 v) { shot.push_back(v); } });
    target.position = { 80, 0 };
    CHECK(gun.get<Shooter>()->fire(gun));
    target.position = { 0, -80 };
    CHECK(gun.get<Shooter>()->fire(gun));
    REQUIRE(shot.size() == 2);
    CHECK(shot[0].x == doctest::Approx(100));
    CHECK(shot[1].y == doctest::Approx(-100));
    // On top of it there is no way to aim.
    target.position = { 0, 0 };
    CHECK_FALSE(gun.get<Shooter>()->fire(gun));
    CHECK(shot.size() == 2);
    // With no target, the direction it is given: straight down is one.
    gun.get<Shooter>()->target = {};
    gun.get<Shooter>()->direction = { 0, 1 };
    CHECK(gun.get<Shooter>()->fire(gun));
    CHECK(shot.back().y == doctest::Approx(100));
}

TEST_CASE_FIXTURE(Fixture, "Shooter: a wait of nothing, or without end, is no wait") {
    for (const float every : { 0.0f, std::numeric_limits<float>::infinity(), 0.25f }) {
        CAPTURE(every);
        World world;
        rmp::Object &gun = box(world, { 0, 0 }, { 10, 10 });
        gun.add<Shooter>(
            { .every = every, .on_shoot = [](rmp::Scene &, Vector2, Vector2) {} });
        for (int i = 0; i < 3; ++i) (void)gun.get<Shooter>()->fire(gun);
        CHECK(gun.get<Shooter>()->shots() == (every == 0.25f ? 1 : 3));
    }
}

TEST_CASE_FIXTURE(Fixture, "Shooter: on its action, and the way it faces") {
    World world;
    rmp::input::action("fire", KEY_X);
    rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    hero.flip_x = true;
    std::vector<Vector2> shot;
    hero.add<Shooter>(
        { .action = "fire",
          .on_shoot = [&](rmp::Scene &, Vector2, Vector2 v) { shot.push_back(v); } });
    frame(world);
    CHECK(shot.empty());
    fake.devices.keys[KEY_X] = true;
    frame(world);
    REQUIRE(shot.size() == 1);
    CHECK(shot[0].x < 0);
}

// ---------------------------------------------------------------------------
// Orbit
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "Orbit: circles its centre, spread among `of`, facing as told") {
    World world;
    rmp::Object &sun = box(world, { 100, 100 }, { 10, 10 });
    rmp::Object &a = box(world, { 0, 0 }, { 4, 4 });
    rmp::Object &b = box(world, { 0, 0 }, { 4, 4 });
    a.add<Orbit>({ .centre = sun.handle<>(),
                   .radius = 50,
                   .degrees_per_second = 90,
                   .face = Face::CENTRE,
                   .index = 0,
                   .of = 2 });
    b.add<Orbit>({ .centre = sun.handle<>(),
                   .radius = 50,
                   .degrees_per_second = 90,
                   .face = Face::OUTWARD,
                   .index = 1,
                   .of = 2 });
    frames(world, 60);
    CHECK(distance(a.position, sun.position) == doctest::Approx(50));
    CHECK(a.position.y == doctest::Approx(150).epsilon(0.01)); // 90 degrees on
    CHECK(b.position.y == doctest::Approx(50).epsilon(0.01));
    CHECK(a.rotation == doctest::Approx(270).epsilon(0.01));
    CHECK(b.rotation == doctest::Approx(270).epsilon(0.01));
    sun.destroy();
    frames(world, 2);
    const Vector2 left = a.position;
    frames(world, 10);
    CHECK(a.position.x == left.x);

    rmp::Object &c = box(world, { 0, 0 }, { 4, 4 });
    c.add<Orbit>({ .point = { 10, 10 }, .radius = 5, .degrees_per_second = 0 });
    frame(world);
    CHECK(c.position.x == doctest::Approx(15));
}

// ---------------------------------------------------------------------------
// Animator
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "Animator: idle, run, flip, hurt and die, skipping what is not there") {
    World world;
    rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    hero.sprite.sheet = sheet_with({ "idle", "run", "die" });
    hero.add<Health>({ .hp = 2, .invulnerable_for = 1, .destroy_on_death = false });
    hero.add<Animator>();
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "idle");
    hero.velocity = { -50, 0 };
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "run");
    CHECK(hero.flip_x);
    hero.get<Health>()->damage(hero, 1); // hurt: no tag, so it runs on
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "run");
    hero.get<Health>()->ours.invulnerable_left = 0;
    hero.get<Health>()->damage(hero, 1);
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "die");
    CHECK_FALSE(hero.sprite.ours.loop);
}

TEST_CASE_FIXTURE(Fixture, "Animator: keep a long tag and restore interrupted playback") {
    World world;
    rmp::Object &hero = world.spawn({});
    const std::string idle = "idle_animation_character_standing";
    hero.sprite.sheet = sheet_with({ idle, "run" });
    hero.add<Animator>({ .idle = idle });
    frames(world, 3);
    CHECK(hero.get<Animator>()->playing() == idle);
    hero.sprite.play("run");
    frame(world);
    CHECK(hero.sprite.playing() == idle);
    hero.velocity.x = 100;
    frame(world);
    CHECK(hero.get<Animator>()->playing() == "run");
}

TEST_CASE_FIXTURE(Fixture, "Animator: in the air, jump and fall; its rules come first") {
    World world;
    rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    hero.gravity_scale = 1;
    hero.sprite.sheet = sheet_with({ "idle", "jump", "fall", "dash" });
    bool dashing = false;
    hero.add<Animator>({ .rules = {} });
    hero.get<Animator>()->rules.push_back(
        AnimationRule{ .tag = "dash", .when = [&](rmp::Object &) { return dashing; } });
    hero.velocity = { 0, -300 };
    rmp::objects::detail::late_update_behaviors(hero, STEP);
    CHECK(hero.get<Animator>()->playing() == "jump");
    hero.velocity = { 0, 300 };
    rmp::objects::detail::late_update_behaviors(hero, STEP);
    CHECK(hero.get<Animator>()->playing() == "fall");
    dashing = true;
    rmp::objects::detail::late_update_behaviors(hero, STEP);
    CHECK(hero.get<Animator>()->playing() == "dash");

    rmp::Object &bare = box(world, { 50, 0 }, { 10, 10 });
    bare.add<Animator>();
    bare.velocity = { 50, 0 };
    rmp::objects::detail::late_update_behaviors(bare, STEP);
    CHECK(bare.get<Animator>()->playing().empty());
    CHECK_FALSE(bare.flip_x);
}

// ---------------------------------------------------------------------------
// Draggable
// ---------------------------------------------------------------------------

namespace {

void drag(rmp::Object &object, Vector2 moved) {
    fake.devices.mouse[0] = true;
    rmp::objects::detail::hold_pointer_for_tests(object);
    rmp::Storage::notify_drag(object, moved);
}

void let_go() { fake.devices.mouse[0] = false; }

} // namespace

TEST_CASE_FIXTURE(Fixture,
                  "Draggable: follows the pointer, and lands on an Area that takes it") {
    World world;
    rmp::Object &slot = box(world, { 100, 0 }, { 40, 40 });
    slot.add<Area>();
    rmp::Object &gem = box(world, { 0, 0 }, { 10, 10 });
    int picks = 0;
    int drops = 0;
    gem.add<Draggable>({ .on_pick = [&](rmp::Object &) { ++picks; },
                         .on_drop = [&](rmp::Object &, rmp::Object &) { ++drops; } });
    drag(gem, { 50, 0 });
    frame(world);
    CHECK(gem.get<Draggable>()->held());
    CHECK(gem.position.x == doctest::Approx(50));
    drag(gem, { 45, 3 });
    frame(world);
    CHECK(gem.position.x == doctest::Approx(95));
    let_go();
    frame(world);
    CHECK_FALSE(gem.get<Draggable>()->held());
    CHECK(picks == 1);
    CHECK(drops == 1);
    CHECK(gem.position.x == doctest::Approx(100));
    CHECK(gem.position.y == doctest::Approx(0));
}

TEST_CASE_FIXTURE(Fixture, "Draggable: rejected, it flies back where it was picked up") {
    World world;
    rmp::Object &slot = box(world, { 100, 0 }, { 40, 40 });
    slot.add<Area>();
    rmp::Object &gem = box(world, { 0, 0 }, { 10, 10 });
    int rejects = 0;
    gem.add<Draggable>({ .accepts = [](rmp::Object &, rmp::Object &) { return false; },
                         .on_reject = [&](rmp::Object &) { ++rejects; } });
    drag(gem, { 100, 0 });
    frame(world);
    let_go();
    frames(world, 30);
    CHECK(rejects == 1);
    CHECK(gem.position.x == doctest::Approx(0));
}

TEST_CASE_FIXTURE(Fixture, "Draggable: a round place takes what is let go of in it") {
    // Issue #148 again: dropped in the corner of the box around it, beside the disc.
    World world;
    rmp::Object &slot = world.spawn({ .shape = rmp::circle(10) });
    slot.add<Area>();
    rmp::Object &gem = world.spawn({ .position = { 9, 9 }, .shape = rmp::circle(4) });
    std::vector<std::string> said;
    gem.add<Draggable>(
        { .on_drop = [&](rmp::Object &, rmp::Object &) { said.emplace_back("drop"); },
          .on_reject = [&](rmp::Object &) { said.emplace_back("reject"); } });
    frame(world);
    REQUIRE(slot.get<Area>()->contains(gem)); // it touches it
    gem.get<Draggable>()->drop(gem);
    CHECK(said == std::vector<std::string>{ "reject" });
    gem.position = { 7, 7 };
    frame(world);
    gem.get<Draggable>()->drop(gem);
    CHECK(said == std::vector<std::string>{ "reject", "drop" });
    CHECK(gem.position.x == doctest::Approx(0));
}

TEST_CASE_FIXTURE(Fixture, "Draggable: what it tells may be the end of it") {
    // Let go of by hand, nobody holds it while the game's code runs.
    World world;
    rmp::Object &gem = world.spawn({ .shape = rmp::circle(4) });
    gem.add<Draggable>({ .on_reject = [](rmp::Object &self) { self.destroy(); } });
    gem.get<Draggable>()->drop(gem);
    CHECK_FALSE(gem.alive());
    rmp::Object &slot = world.spawn({ .shape = rmp::circle(10) });
    slot.add<Area>();
    rmp::Object &other = world.spawn({ .shape = rmp::circle(4) });
    other.add<Draggable>(
        { .on_drop = [](rmp::Object &self, rmp::Object &) { self.destroy(); } });
    frame(world);
    other.get<Draggable>()->drop(other);
    CHECK_FALSE(other.alive());
    frame(world);
    CHECK(world.object_count() == 1);
}

TEST_CASE_FIXTURE(
    Fixture, "Animator: a rule whose tag the sheet has not lets the next one speak") {
    World world;
    rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    hero.sprite.sheet = sheet_with({ "idle", "dash" });
    hero.add<Animator>({ .rules = {} });
    const auto always = [](rmp::Object &) { return true; };
    hero.get<Animator>()->rules.push_back(AnimationRule{ .tag = "nope", .when = always });
    rmp::objects::detail::late_update_behaviors(hero, STEP);
    CHECK(hero.get<Animator>()->playing() == "idle");
    hero.get<Animator>()->rules.push_back(AnimationRule{ .tag = "dash", .when = always });
    rmp::objects::detail::late_update_behaviors(hero, STEP);
    CHECK(hero.get<Animator>()->playing() == "dash");
}

TEST_CASE_FIXTURE(Fixture, "Draggable: of two places it is over, the nearest takes it") {
    for (const bool near_first : { true, false }) {
        CAPTURE(near_first);
        World world;
        const auto place = [&](float x) -> rmp::Object & {
            rmp::Object &made = box(world, { x, 0 }, { 60, 60 });
            made.add<Area>();
            return made;
        };
        rmp::Object &first = place(near_first ? 10.0f : 25.0f);
        rmp::Object &second = place(near_first ? 25.0f : 10.0f);
        rmp::Object &near = near_first ? first : second;
        rmp::Object &gem = box(world, { 0, 0 }, { 10, 10 });
        rmp::Handle<> taken;
        gem.add<Draggable>({ .on_drop = [&](rmp::Object &, rmp::Object &by) {
            taken = by.handle<>();
        } });
        gem.get<Draggable>()->drop(gem);
        CHECK(taken == near.handle<>());
        // Gone, though not collected yet, it takes nothing: the other one does.
        gem.position = { 0, 0 };
        near.destroy();
        gem.get<Draggable>()->drop(gem);
        CHECK(taken == (near_first ? second : first).handle<>());
    }
}

TEST_CASE_FIXTURE(Fixture,
                  "Draggable: over a place that will not have it, it is rejected") {
    World world;
    box(world, { 0, 0 }, { 60, 60 }).add<Area>();
    rmp::Object &gem = box(world, { 5, 0 }, { 10, 10 });
    bool wanted = false;
    int drops = 0;
    int rejects = 0;
    gem.add<Draggable>({ .return_if_rejected = false,
                         .accepts = [&](rmp::Object &, rmp::Object &) { return wanted; },
                         .on_drop = [&](rmp::Object &, rmp::Object &) { ++drops; },
                         .on_reject = [&](rmp::Object &) { ++rejects; } });
    gem.get<Draggable>()->drop(gem);
    CHECK(rejects == 1);
    CHECK(gem.position.x == 5);
    wanted = true;
    gem.get<Draggable>()->drop(gem);
    CHECK(drops == 1);
    CHECK(rejects == 1);
    CHECK(gem.position.x == 0);
}

TEST_CASE_FIXTURE(
    Fixture, "Draggable: held under a pointer that does not move, and one snapped way") {
    World world;
    rmp::Object &tile = box(world, { 0, 0 }, { 10, 10 });
    tile.add<Draggable>({ .snap = { 0, 32 }, .return_if_rejected = false });
    drag(tile, { 37, 37 });
    frames(world, 3);
    CHECK(tile.get<Draggable>()->held());
    CHECK(tile.position.x == doctest::Approx(37));
    let_go();
    frame(world);
    CHECK_FALSE(tile.get<Draggable>()->held());
    CHECK(tile.position.x == doctest::Approx(37)); // no step along x
    CHECK(tile.position.y == doctest::Approx(32));
}

TEST_CASE_FIXTURE(Fixture,
                  "Draggable: thrown past any side of its bounds, it stops there") {
    World world;
    rmp::Object &puck = box(world, { 0, 0 }, { 10, 10 });
    puck.add<Draggable>({ .throwable = true, .bounds = { -50, -50, 100, 100 } });
    const auto thrown_to = [&](Vector2 at, Vector2 velocity) {
        puck.position = at;
        puck.velocity = velocity;
        puck.get<Draggable>()->_update(puck, STEP);
        return puck.position;
    };
    struct Row {
        Vector2 at;
        Vector2 ends;
    };
    const std::vector<Row> rows{
        { { 60, 0 }, { 50, 0 } },   { { -60, 0 }, { -50, 0 } },
        { { 0, 60 }, { 0, 50 } },   { { 0, -60 }, { 0, -50 } },
        { { 50, 50 }, { 50, 50 } }, { { -50, -50 }, { -50, -50 } }
    };
    for (const auto &row : rows) {
        CAPTURE(row.at.x);
        CAPTURE(row.at.y);
        // Thrown straight down, so that what is across is not what makes it a throw.
        const Vector2 ends = thrown_to(row.at, { 0, 300 });
        CHECK(ends.x == row.ends.x);
        CHECK(ends.y == row.ends.y);
        const bool stopped = row.at.x != row.ends.x || row.at.y != row.ends.y;
        CHECK((puck.velocity.y == 0) == stopped);
    }
    // Bounds with no height, or no width, are none.
    for (const Rectangle none :
         { Rectangle{ -50, -50, 100, 0 }, Rectangle{ -50, -50, 0, 100 } }) {
        puck.get<Draggable>()->bounds = none;
        CHECK(thrown_to({ 60, 60 }, { 0, 300 }).x == 60);
    }
}

TEST_CASE_FIXTURE(Fixture, "Draggable: snapped, bounded, and thrown") {
    World world;
    rmp::Object &tile = box(world, { 0, 0 }, { 10, 10 });
    tile.add<Draggable>({ .snap = { 32, 32 },
                          .bounds = { -100, -100, 200, 200 },
                          .return_if_rejected = false });
    drag(tile, { 500, 37 });
    frame(world);
    CHECK(tile.position.x == doctest::Approx(100)); // the bounds
    let_go();
    frame(world);
    CHECK(tile.position.x == doctest::Approx(96));
    CHECK(tile.position.y == doctest::Approx(32));

    rmp::Object &puck = box(world, { 0, 200 }, { 10, 10 });
    puck.add<Draggable>({ .throwable = true, .return_if_rejected = false });
    for (int i = 0; i < 4; ++i) {
        drag(puck, { 5, 0 });
        frame(world);
    }
    let_go();
    frame(world);
    CHECK(puck.velocity.x > 100);
    frames(world, 300);
    CHECK(puck.velocity.x == 0);
}

TEST_CASE_FIXTURE(Fixture, "Draggable: a throw stays a number, whatever its friction") {
    // Nightly finding #126. An infinite friction stops it dead, and a frame of no
    // time -- the first after a pause -- changes nothing, where inf * 0 was no number.
    World world;
    rmp::Object &puck = box(world, { 0, 0 }, { 10, 10 });
    puck.add<Draggable>({ .throwable = true,
                          .friction = std::numeric_limits<float>::infinity(),
                          .return_if_rejected = false });
    puck.velocity = Vector2{ 120, 0 };
    puck.get<Draggable>()->_update(puck, 0);
    CHECK(puck.velocity.x == 120);
    puck.get<Draggable>()->_update(puck, 1.0f / 60);
    CHECK(puck.velocity.x == 0);
    // One that is no number is said, and the throw goes on as it was.
    puck.get<Draggable>()->friction = std::numeric_limits<float>::quiet_NaN();
    puck.velocity = Vector2{ 120, 0 };
    puck.get<Draggable>()->_update(puck, 1.0f / 60);
    CHECK(puck.velocity.x == 120);
}

// ---------------------------------------------------------------------------
// Patrol
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "Patrol: waypoints in a loop, waiting at each") {
    World world;
    rmp::Object &bat = box(world, { 0, 0 }, { 8, 8 });
    bat.add<Patrol>(
        { .waypoints = { { 0, 0 }, { 60, 0 }, { 60, 60 } }, .speed = 60, .wait = 0.5f });
    frame(world); // at the first: waits
    CHECK(bat.get<Patrol>()->heading_for() == 1);
    frames(world, 30);
    frames(world, 62);
    CHECK(bat.position.x == doctest::Approx(60));
    CHECK(bat.get<Patrol>()->heading_for() == 2);
    frames(world, 200);
    CHECK(bat.get<Patrol>()->heading_for() == 0); // round to the first
}

TEST_CASE_FIXTURE(Fixture, "Patrol: ping_pong turns back at each end, and flips") {
    World world;
    rmp::Object &bat = box(world, { 0, 0 }, { 8, 8 });
    bat.sprite.sheet = sheet_with({ "walk", "idle" });
    bat.add<Patrol>({ .waypoints = { { 0, 0 }, { 30, 0 }, { 60, 0 } },
                      .speed = 120,
                      .ping_pong = true });
    std::vector<int> heading;
    for (int i = 0; i < 120; ++i) {
        frame(world);
        const int h = bat.get<Patrol>()->heading_for();
        if (heading.empty() || heading.back() != h) heading.push_back(h);
    }
    REQUIRE(heading.size() >= 5);
    CHECK(heading[0] == 1);
    CHECK(heading[1] == 2);
    CHECK(heading[2] == 1);
    CHECK(heading[3] == 0);
    CHECK(heading[4] == 1);
    CHECK(bat.sprite.playing() == "walk");
}

TEST_CASE_FIXTURE(Fixture,
                  "Patrol: walking the floor turns at a wall and before a ledge") {
    World world;
    give_map(world.map,
             {
                 "..........",
                 "..........",
                 "#........#",
                 "######....",
             });
    rmp::Object &goomba = box(world, cell(2, 2), { 14, 14 });
    goomba.add<Patrol>({ .speed = 60 });
    float right_most = 0;
    float left_most = 1000;
    for (int i = 0; i < 400; ++i) {
        frame(world);
        right_most = std::max(right_most, goomba.position.x);
        left_most = std::min(left_most, goomba.position.x);
    }
    CHECK(right_most < 6 * 16 + 1); // the ledge, at x = 96
    CHECK(right_most > 4 * 16);
    CHECK(left_most > 16 - 1); // the wall, ending at x = 16
    CHECK(left_most < 2 * 16);

    rmp::Object &fearless = box(world, cell(3, 2), { 14, 14 });
    fearless.add<Patrol>({ .speed = 60, .turn_at_ledges = false });
    float furthest = 0;
    for (int i = 0; i < 120; ++i) {
        frame(world);
        furthest = std::max(furthest, fearless.position.x);
    }
    CHECK(furthest > 7 * 16); // past the ledge, to the wall
    CHECK(furthest < 9 * 16);
}

// ---------------------------------------------------------------------------
// find_path and Pathfind
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "find_path: around a wall, never through a corner") {
    World world;
    give_map(world.map,
             {
                 "......",
                 ".####.",
                 "......",
             });
    const auto path = rmp::find_path(world.map, cell(0, 0), cell(5, 2));
    REQUIRE_FALSE(path.empty());
    CHECK(path.back().x == doctest::Approx(cell(5, 2).x));
    Vector2 was = cell(0, 0);
    for (const Vector2 p : path) {
        CHECK_FALSE(world.map.solid_at(p));
        // No step crosses a solid cell's corner: the midpoint of each step
        // and the two cells beside a diagonal are open.
        CHECK_FALSE(world.map.solid_at(Vector2{ (was.x + p.x) / 2, (was.y + p.y) / 2 }));
        if (p.x != was.x && p.y != was.y) {
            CHECK_FALSE(world.map.solid_at(Vector2{ p.x, was.y }));
            CHECK_FALSE(world.map.solid_at(Vector2{ was.x, p.y }));
        }
        was = p;
    }
    // Four directions: the steps are all straight, and there are more.
    const auto straight =
        rmp::find_path(world.map, cell(0, 0), cell(5, 2), { .diagonal = false });
    REQUIRE_FALSE(straight.empty());
    CHECK(straight.size() >= path.size());
    was = cell(0, 0);
    for (const Vector2 p : straight) {
        CHECK((p.x == was.x || p.y == was.y));
        was = p;
    }
}

TEST_CASE_FIXTURE(Fixture, "find_path: the ends, no way, and clearance") {
    World world;
    give_map(world.map,
             {
                 "..#...",
                 "..#...",
                 "..#...",
             });
    CHECK(rmp::find_path(world.map, cell(0, 0), cell(5, 0)).empty()); // no way
    CHECK(rmp::find_path(world.map, cell(0, 0), cell(2, 0)).empty()); // into a wall
    CHECK(rmp::find_path(world.map, { -50, 0 }, cell(1, 1)).empty()); // outside
    CHECK(rmp::find_path(world.map, cell(0, 0), { NAN, 0 }).empty());
    const auto here = rmp::find_path(world.map, cell(0, 0), { 3, 4 });
    REQUIRE(here.size() == 1);
    CHECK(here[0].x == 3);
    const rmp::Tilemap none;
    CHECK(rmp::find_path(none, { 0, 0 }, { 1, 1 }).empty());

    World corridor;
    give_map(corridor.map,
             {
                 "#########",
                 "#.......#",
                 "####.####",
                 "#.......#",
                 "#########",
             });
    CHECK_FALSE(rmp::find_path(corridor.map, cell(1, 1), cell(1, 3)).empty());
    // Wider than the gap: no way through it.
    CHECK(rmp::find_path(corridor.map, cell(1, 1), cell(1, 3), { .clearance = 10 })
              .empty());
}

namespace {

// An LDtk level of one IntGrid layer, '#' a solid cell: the layer's cells of `grid`
// units, the layer moved by `offset`, and the level as wide and as high as it says.
struct Ldtk {
    std::vector<std::string> rows;
    int width = 0; // 0 = its cells
    int height = 0;
    int offset_x = 0;
    int offset_y = 0;
    int grid = 16;
    std::vector<Ldtk> over; // more layers of walls, each with its own cells
};

std::string ldtk_layer(const Ldtk &layer) {
    std::string cells;
    for (const std::string &row : layer.rows) {
        for (const char c : row) {
            if (!cells.empty()) cells += ',';
            cells += c == '#' ? "1" : "0";
        }
    }
    return R"({"__identifier":"Wall","__type":"IntGrid","layerDefUid":1,"__gridSize":)" +
        std::to_string(layer.grid) + R"(,"__cWid":)" +
        std::to_string(layer.rows[0].size()) + R"(,"__cHei":)" +
        std::to_string(layer.rows.size()) + R"(,"__pxTotalOffsetX":)" +
        std::to_string(layer.offset_x) + R"(,"__pxTotalOffsetY":)" +
        std::to_string(layer.offset_y) + R"(,"intGridCsv":[)" + cells + "]}";
}

void give_ldtk(rmp::Tilemap &map, const Ldtk &level) {
    const auto of_cells = [&level](std::size_t cells) {
        return std::to_string(cells * static_cast<std::size_t>(level.grid));
    };
    const std::string wide =
        level.width > 0 ? std::to_string(level.width) : of_cells(level.rows[0].size());
    const std::string high =
        level.height > 0 ? std::to_string(level.height) : of_cells(level.rows.size());
    std::string layers = ldtk_layer(level);
    for (const Ldtk &layer : level.over) layers += "," + ldtk_layer(layer);
    const std::string text =
        R"({"jsonVersion":"1.5.3","defs":{"layers":[{"uid":1,"intGridValues":)"
        R"([{"identifier":"Solid","value":1}]}]},"levels":[{"identifier":"L","pxWid":)" +
        wide + R"(,"pxHei":)" + high + R"(,"layerInstances":[)" + layers + "]}]}";
    rmp::tilemap::detail::Access::adopt(
        map,
        rmp::tilemap::detail::parse_map(text.data(), static_cast<int>(text.size()),
                                        "test.ldtk", ""));
    REQUIRE(map.valid());
}

// Whether anything solid is met on the way, looked at a sixteenth of a unit at a time:
// slow, and with nothing to be wrong about.
bool walked_through_a_wall(const rmp::Tilemap &map, Vector2 a, Vector2 b) {
    const int steps = static_cast<int>(std::ceil(distance(a, b) * 16)) + 1;
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        if (map.solid_at(Vector2{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t }))
            return true;
    }
    return false;
}

// A path is one when it starts here, ends there, and nothing is in the way.
void check_path(const rmp::Tilemap &map, const std::vector<Vector2> &path, Vector2 from,
                Vector2 to) {
    REQUIRE_FALSE(path.empty());
    CHECK(path.back().x == to.x);
    CHECK(path.back().y == to.y);
    Vector2 was = from;
    for (const Vector2 p : path) {
        CAPTURE(was.x);
        CAPTURE(was.y);
        CAPTURE(p.x);
        CAPTURE(p.y);
        CHECK_FALSE(walked_through_a_wall(map, was, p));
        was = p;
    }
}

} // namespace

TEST_CASE_FIXTURE(Fixture, "find_path: the ends are where they are, not in what cell") {
    // Issue #139. A layer moved by half a cell has its walls across the lines of the
    // map's own grid: the middles of the cells were looked at, and an end inside the
    // wall was in a cell whose middle was clear.
    for (const int offset : { 0, 1, 8, 15, -8 }) {
        CAPTURE(offset);
        World world;
        give_ldtk(world.map, { .rows = { "....", ".#..", "...." }, .offset_x = offset });
        const auto at = static_cast<float>(offset);
        const Vector2 wall{ 16 + at + 10, 24 }; // in the wall, ten units from its left
        const Vector2 corner{ 8, 8 };
        REQUIRE(world.map.solid_at(wall));
        CHECK(rmp::find_path(world.map, corner, wall).empty());
        CHECK(rmp::find_path(world.map, wall, corner).empty());
        // By its two faces, just outside.
        const Vector2 left{ 16 + at - 0.5f, 24 };
        const Vector2 right{ 32 + at + 0.5f, 24 };
        check_path(world.map, rmp::find_path(world.map, corner, left), corner, left);
        check_path(world.map, rmp::find_path(world.map, right, corner), right, corner);
        // And from one side of it to the other.
        check_path(world.map, rmp::find_path(world.map, left, right), left, right);
        check_path(world.map, rmp::find_path(world.map, right, left), right, left);
        // Down as across.
        World down;
        give_ldtk(down.map,
                  { .rows = { "...", ".#.", "...", "..." }, .offset_y = offset });
        const Vector2 top{ 24, 16 + at - 0.5f };
        const Vector2 bottom{ 24, 32 + at + 0.5f };
        CHECK(rmp::find_path(down.map, corner, { 24, 16 + at + 10 }).empty());
        check_path(down.map, rmp::find_path(down.map, top, bottom), top, bottom);
    }
}

TEST_CASE_FIXTURE(Fixture, "find_path: what the map's edge leaves of a cell is walked") {
    // Issue #140. A level 56 wide has three cells and a half, and the half was not
    // there: nothing in it could be walked to, or from.
    for (const int extra : { 1, 8, 15 }) {
        CAPTURE(extra);
        const int size = 48 + extra;
        const auto edge = static_cast<float>(size);
        World world;
        give_ldtk(world.map,
                  { .rows = { "....", ".#..", "....", "...." },
                    .width = size,
                    .height = size });
        const Vector2 from{ 8, 8 };
        for (const Vector2 to : { Vector2{ edge - 0.5f, 8 }, Vector2{ 8, edge - 0.5f },
                                  Vector2{ edge - 0.5f, edge - 0.5f } }) {
            check_path(world.map, rmp::find_path(world.map, from, to), from, to);
            check_path(world.map, rmp::find_path(world.map, to, from), to, from);
            check_path(world.map,
                       rmp::find_path(world.map, from, to, { .diagonal = false }), from,
                       to);
        }
        // Past the edge there is no map, though the cell goes on.
        CHECK(rmp::find_path(world.map, from, { edge, 8 }).empty());
        CHECK(rmp::find_path(world.map, from, { edge + 0.5f, 8 }).empty());
        CHECK(rmp::find_path(world.map, from, { 8, edge }).empty());
    }
    // A layer that begins before the map, too: its first cell is cut on the left.
    World world;
    give_ldtk(world.map,
              { .rows = { ".....", "..#..", "....." }, .width = 64, .offset_x = -8 });
    const Vector2 from{ 0.5f, 24 };
    const Vector2 to{ 60, 24 };
    check_path(world.map, rmp::find_path(world.map, from, to), from, to);
}

TEST_CASE_FIXTURE(Fixture, "find_path: the shortest there is, whatever is cut or moved") {
    // A cell that is cut is less to cross, and a guess that did not know it would
    // take a way that is longer. Against Dijkstra's, which guesses nothing: the way
    // back is as long as the way there, and no way through one more place is shorter.
    const auto length = [](const std::vector<Vector2> &path, Vector2 from) {
        float all = 0;
        for (const Vector2 p : path) {
            all += distance(from, p);
            from = p;
        }
        return all;
    };
    for (const int offset : { 0, 5, -5 }) {
        for (const int width : { 128, 121, 115 }) {
            for (const bool diagonal : { true, false }) {
                CAPTURE(offset);
                CAPTURE(width);
                CAPTURE(diagonal);
                World world;
                give_ldtk(world.map,
                          { .rows = { "........", ".###.#..", "...#.#..", ".#.....#",
                                      ".####.#.", "........" },
                            .width = width,
                            .offset_x = offset });
                const rmp::PathOptions options{ .diagonal = diagonal };
                const auto cx = static_cast<float>(offset);
                const auto middle = [cx](int c, int r) {
                    return Vector2{ static_cast<float>(c) * 16 + 8 + cx,
                                    static_cast<float>(r) * 16 + 8 };
                };
                const Vector2 from = middle(1, 0);
                const Vector2 to = middle(5, 5);
                const auto there = rmp::find_path(world.map, from, to, options);
                const auto back = rmp::find_path(world.map, to, from, options);
                check_path(world.map, there, from, to);
                const float whole = length(there, from);
                CHECK(whole == doctest::Approx(length(back, to)));
                for (int c = 1; c < 7; ++c) {
                    for (int r = 0; r < 6; ++r) {
                        const Vector2 by = middle(c, r);
                        if (world.map.solid_at(by) || (c == 1 && r == 0) ||
                            (c == 5 && r == 5)) {
                            continue;
                        }
                        const auto one = rmp::find_path(world.map, from, by, options);
                        const auto two = rmp::find_path(world.map, by, to, options);
                        if (one.empty() || two.empty()) continue;
                        CHECK(length(one, from) + length(two, by) >= whole - 0.01f);
                    }
                }
            }
        }
    }
}

TEST_CASE_FIXTURE(Fixture,
                  "find_path: two layers of walls, neither on the other's lines") {
    // Solid cells of two grids: the search is over the one with more of them, and a
    // wall of the other stands across its cells.
    const std::vector<std::string> room{ "########", "#......#", "#......#", "#......#",
                                         "########" };
    const auto fine = [](int column, int row, int columns, int rows) {
        std::vector<std::string> made(20, std::string(32, '.'));
        for (int r = row; r < row + rows; ++r)
            for (int c = column; c < column + columns; ++c)
                made[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)] = '#';
        return made;
    };
    // A post of 4 by 8 in the middle of the cell (3, 2), which is x 48 to 64 and
    // y 32 to 48. Its two sides are one cell, with the post between them.
    World post;
    give_ldtk(post.map,
              { .rows = room, .over = { { .rows = fine(13, 9, 1, 2), .grid = 4 } } });
    REQUIRE(post.map.solid_at({ 54, 40 }));
    const Vector2 left{ 50, 40 };
    const Vector2 right{ 60, 40 };
    check_path(post.map, rmp::find_path(post.map, left, right), left, right);
    check_path(post.map, rmp::find_path(post.map, right, left), right, left);
    // And with nothing in the way in that same cell it is one step.
    CHECK(rmp::find_path(post.map, { 57, 34 }, { 60, 46 }).size() == 1);

    // A wall four thick from the ceiling to a gap of 8 at the bottom, and from the
    // ceiling to the floor.
    for (const bool gap : { true, false }) {
        CAPTURE(gap);
        World wall;
        give_ldtk(wall.map,
                  { .rows = room,
                    .over = { { .rows = fine(15, 4, 1, gap ? 10 : 12), .grid = 4 } } });
        const Vector2 from{ 24, 24 };
        const Vector2 to{ 104, 24 };
        const auto path = rmp::find_path(wall.map, from, to);
        if (gap) {
            check_path(wall.map, path, from, to);
            // A walker 10 wide does not go through a gap of 8, and one of 6 does.
            const auto wide = rmp::find_path(wall.map, from, to, { .clearance = 5 });
            CHECK(wide.empty());
        } else {
            CHECK(path.empty());
        }
    }

    // One cell of a corridor has a stud in its ceiling, four units from where a walker
    // goes through: a wide one has no way past it.
    World narrow;
    give_ldtk(narrow.map,
              { .rows = { "#######", "#.....#", "#######" },
                .over = { { .rows = fine(14, 4, 1, 1), .grid = 4 } } });
    const Vector2 before = cell(2, 1);
    const Vector2 after = cell(4, 1);
    check_path(narrow.map, rmp::find_path(narrow.map, before, after, { .clearance = 3 }),
               before, after);
    CHECK(rmp::find_path(narrow.map, before, after, { .clearance = 5 }).empty());

    // Shifted by half a cell against each other, the same: neither is on the other's
    // lines, and what is found goes through nothing.
    World shifted;
    give_ldtk(shifted.map,
              { .rows = { "........", ".######.", "........", "........", "........" },
                .over = { { .rows = { "........", "........", "........", ".####...",
                                      "........" },
                            .offset_x = 8,
                            .offset_y = 8 } } });
    const Vector2 from{ 60, 40 };
    for (const Vector2 to : { Vector2{ 60, 8 }, Vector2{ 60, 76 }, Vector2{ 8, 60 },
                              Vector2{ 120, 60 }, Vector2{ 121, 24 } }) {
        check_path(shifted.map, rmp::find_path(shifted.map, from, to), from, to);
        check_path(shifted.map, rmp::find_path(shifted.map, to, from), to, from);
    }
}

TEST_CASE_FIXTURE(Fixture, "Pathfind: it goes to the goal, and back when it is moved") {
    // Issue #136. The goal was reached a whole step short of it, and once there it was
    // there for good: pushed to the other end of the level it stood where it fell.
    for (const float delta : { 0.1f, 1.0f / 30, 1.0f / 60, 1.0f / 144 }) {
        for (const bool map : { false, true }) {
            CAPTURE(delta);
            CAPTURE(map);
            World world;
            if (map) give_map(world.map, { "................", "................" });
            const Vector2 goal{ 50, 8 };
            rmp::Object &walker = world.spawn({ .position = { 0, 8 } });
            const auto &path = walker.add<Pathfind>(
                { .goal = goal, .speed = 100, .repath_every = 0.25f });
            const auto walk = [&](float seconds) {
                const int most = static_cast<int>(seconds / delta) + 2;
                float was = distance(walker.position, goal);
                for (int i = 0; i < most && !path.arrived(); ++i) {
                    frame(world, delta);
                    const float now = distance(walker.position, goal);
                    // Never past it and back, and never faster than it goes.
                    CHECK(now <= was + 0.001f);
                    CHECK(was - now <= 100 * delta + 0.001f);
                    was = now;
                }
            };
            walk(0.6f);
            CHECK(path.arrived());
            CHECK(distance(walker.position, goal) <= 0.01f);
            CHECK(walker.velocity.x == 0);
            // It stays, and looks for no way every frame.
            for (int i = 0; i < 10; ++i) frame(world, delta);
            CHECK(path.arrived());
            CHECK(distance(walker.position, goal) <= 0.01f);
            // A nudge is not worth walking back for; the far end of the level is.
            walker.position.x += 1.5f;
            frame(world, 0.3f);
            CHECK(path.arrived());
            walker.position = Vector2{ 200, 8 };
            frame(world, 0.3f);
            CHECK_FALSE(path.arrived());
            CHECK(walker.position.x < 200);
            walk(2);
            CHECK(path.arrived());
            CHECK(distance(walker.position, goal) <= 0.01f);
        }
    }
}

TEST_CASE_FIXTURE(Fixture, "Pathfind: with no way there it waits, and looks when moved") {
    World world;
    give_map(world.map, { "..#.....", "..#.....", "..#....." });
    rmp::Object &rat = box(world, cell(0, 1), { 4, 4 });
    const auto &path =
        rat.add<Pathfind>({ .goal = cell(6, 1), .speed = 80, .repath_every = 0.2f });
    frames(world, 30);
    CHECK(path.arrived()); // as near as it gets, which is where it is
    CHECK(path.path().empty());
    CHECK(rat.position.x == doctest::Approx(cell(0, 1).x));
    rat.position = cell(4, 1); // over the wall
    frames(world, 60);
    CHECK(distance(rat.position, cell(6, 1)) <= 0.01f);
    CHECK(path.arrived());
}

TEST_CASE_FIXTURE(Fixture,
                  "Pathfind: somebody standing on the goal does not hold it up") {
    // A crowd sent to one place: the first is on it, and the others are as near as
    // that one lets them. They are there, and stay there.
    World world;
    rmp::Object &post = box(world, { 100, 0 }, { 2, 2 });
    post.solid = true;
    post.immovable = true;
    rmp::Object &walker = box(world, { 0, 0 }, { 1, 1 });
    walker.solid = true;
    const auto &path = walker.add<Pathfind>({ .goal = Vector2{ 100, 0 }, .speed = 120 });
    frames(world, 90);
    CHECK(path.arrived());
    CHECK(walker.velocity.x == 0);
    CHECK(walker.position.x == doctest::Approx(98.5).epsilon(0.001));
}

TEST_CASE_FIXTURE(Fixture,
                  "Pathfind: walks round the wall to its goal, and to a target") {
    World world;
    give_map(world.map,
             {
                 "........",
                 ".######.",
                 "........",
             });
    rmp::Object &rat = box(world, cell(0, 2), { 8, 8 });
    rat.add<Pathfind>({ .goal = cell(7, 0), .speed = 120 });
    for (int i = 0; i < 240 && !rat.get<Pathfind>()->arrived(); ++i) {
        frame(world);
        CHECK_FALSE(world.map.solid_at(rat.position));
    }
    CHECK(rat.get<Pathfind>()->arrived());
    CHECK(distance(rat.position, cell(7, 0)) < 3);
    CHECK(rat.get<Pathfind>()->path().empty());

    rmp::Object &cheese = box(world, cell(0, 0), { 4, 4 });
    cheese.collision_layer = 0;
    cheese.collision_mask = 0;
    rat.get<Pathfind>()->target = cheese.handle<>();
    frame(world);
    CHECK_FALSE(rat.get<Pathfind>()->path().empty());
    for (int i = 0; i < 240 && !rat.get<Pathfind>()->arrived(); ++i) frame(world);
    CHECK(distance(rat.position, cheese.position) < 3);
    // With no fallback destination, another controller owns velocity.
    rat.get<Pathfind>()->goal.reset();
    cheese.destroy();
    frame(world);
    rat.velocity = { 7, 0 };
    frame(world);
    CHECK(rat.velocity.x == 7); // nowhere to go: it leaves the velocity alone
}

// ---------------------------------------------------------------------------
// Chase
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "Chase: spots in sight, pauses the Patrol, gives up and goes home") {
    World world;
    give_map(world.map,
             {
                 "....................",
                 "....................",
                 "....................",
             });
    rmp::Object &player = box(world, cell(18, 1), { 8, 8 });
    rmp::Object &guard = box(world, cell(2, 1), { 8, 8 });
    int spots = 0;
    int loses = 0;
    guard.add<Patrol>({ .waypoints = { cell(2, 1), cell(3, 1) }, .speed = 10 });
    guard.add<Chase>({ .target = player.handle<>(),
                       .speed = 60,
                       .sight = 100,
                       .lose_after = 0.5f,
                       .on_spot = [&](rmp::Object &, rmp::Object &) { ++spots; },
                       .on_lose = [&](rmp::Object &) { ++loses; } });
    frames(world, 5);
    CHECK(spots == 0);
    CHECK(guard.enabled<Patrol>());
    player.position = cell(7, 1);
    frame(world);
    CHECK(spots == 1);
    CHECK(guard.get<Chase>()->chasing());
    CHECK_FALSE(guard.enabled<Patrol>());
    frames(world, 10);
    CHECK(guard.velocity.x > 0);
    player.position = cell(19, 1); // out of sight
    player.position.y += 100;
    frames(world, 40);
    CHECK(loses == 1);
    CHECK_FALSE(guard.get<Chase>()->chasing());
    frames(world, 200);
    CHECK(guard.enabled<Patrol>()); // home, and patrolling again
}

TEST_CASE_FIXTURE(Fixture, "Chase: a wall hides the target, and so does its back") {
    World world;
    give_map(world.map,
             {
                 "..........",
                 ".....#....",
                 "..........",
             });
    rmp::Object &player = box(world, cell(8, 1), { 8, 8 });
    rmp::Object &guard = box(world, cell(2, 1), { 8, 8 });
    guard.add<Chase>({ .target = player.handle<>(), .sight = 0 });
    frame(world);
    CHECK_FALSE(guard.get<Chase>()->sees());
    guard.get<Chase>()->line_of_sight = false;
    frame(world);
    CHECK(guard.get<Chase>()->sees());

    rmp::Object &watcher = box(world, cell(2, 0), { 8, 8 });
    watcher.flip_x = true; // looks left
    watcher.add<Chase>({ .target = player.handle<>(), .sight = 0, .fov = 90 });
    player.position = cell(8, 0);
    frame(world);
    CHECK_FALSE(watcher.get<Chase>()->sees());
    player.position = cell(0, 0);
    frame(world);
    CHECK(watcher.get<Chase>()->sees());
}

TEST_CASE_FIXTURE(
    Fixture,
    "Pathfind: a first goal given after an idle frame is a goal, the origin too") {
    // Issue #91: an agent spawned idle and sent to (0, 0) a frame later stood
    // still and said it had arrived -- the place it had last aimed for was
    // (0, 0) too, by default, and the idle frame had marked it arrived.
    World world;
    rmp::Object &idle = world.spawn({ .position = { 30, 0 } });
    idle.add<Pathfind>();
    rmp::Object &told = world.spawn({ .position = { 30, 0 } });
    told.add<Pathfind>({ .goal = Vector2{ 0, 0 } });
    frame(world); // the idle one has nowhere to go
    CHECK(idle.position.x == doctest::Approx(30));
    CHECK(idle.get<Pathfind>()->arrived());

    idle.get<Pathfind>()->goal = Vector2{ 0, 0 };
    frame(world);
    CHECK(idle.position.x < 30); // it set out
    CHECK_FALSE(idle.get<Pathfind>()->arrived());
    frames(world, 60);
    CHECK(idle.position.x == doctest::Approx(told.position.x));
    CHECK(idle.get<Pathfind>()->arrived());

    SUBCASE("and a goal taken away and given back is a goal again") {
        idle.get<Pathfind>()->goal = std::nullopt;
        frame(world);
        idle.position = { 30, 0 };
        idle.get<Pathfind>()->goal = Vector2{ 0, 0 };
        frame(world);
        CHECK(idle.position.x < 30);
        CHECK_FALSE(idle.get<Pathfind>()->arrived());
    }
}

TEST_CASE_FIXTURE(Fixture, "Chase: steers a Pathfind round the wall when it has one") {
    World world;
    give_map(world.map,
             {
                 "..........",
                 "..#######.",
                 "..........",
             });
    const rmp::Object &player = box(world, cell(9, 2), { 8, 8 });
    rmp::Object &hound = box(world, cell(9, 0), { 8, 8 });
    hound.add<Pathfind>();
    hound.add<Chase>({ .target = player.handle<>(),
                       .speed = 90,
                       .sight = 0,
                       .line_of_sight = false,
                       .stop_distance = 4 });
    for (int i = 0; i < 120; ++i) {
        frame(world);
        CHECK_FALSE(world.map.solid_at(hound.position));
    }
    CHECK(distance(hound.position, player.position) < 10);
}

TEST_CASE_FIXTURE(Fixture, "Chase: it stops at who it chases, however long the frame") {
    // Issue #135. At full speed the last step went past, and the next one back past it
    // again, for as long as the two of them stood there.
    for (const float delta : { 0.25f, 0.1f, 1.0f / 30, 1.0f / 60, 1.0f / 144 }) {
        for (const float stop : { 0.0f, 5.0f, 20.0f }) {
            for (const Vector2 at : { Vector2{ 100, 0 }, Vector2{ -60, 80 } }) {
                CAPTURE(delta);
                CAPTURE(stop);
                CAPTURE(at.x);
                World world;
                rmp::Object &prey = world.spawn({ .position = at });
                rmp::Object &hunter = world.spawn();
                hunter.add<Chase>(
                    { .target = prey.handle<>(), .speed = 120, .stop_distance = stop });
                float was = distance(hunter.position, at);
                for (int i = 0; i < static_cast<int>(1.2f / delta) + 1; ++i) {
                    frame(world, delta);
                    const float now = distance(hunter.position, at);
                    CHECK(now <= was + 0.001f); // never past it
                    CHECK(now >= stop - 0.001f);
                    was = now;
                }
                // Within a unit of it, or as far from it as it was told to stay.
                CHECK(was <= std::max(stop + 0.02f, 1.0f));
                CHECK(hunter.velocity.x == 0);
                CHECK(hunter.velocity.y == 0);
                CHECK(hunter.get<Chase>()->sees());
                // It starts again when the other goes.
                prey.position.x += 50;
                const float left = distance(hunter.position, prey.position);
                frame(world, delta);
                CHECK(distance(hunter.position, prey.position) < left);
            }
        }
    }
}

TEST_CASE_FIXTURE(Fixture,
                  "Chase: home is where it goes back to, at any frame's length") {
    for (const float delta : { 0.1f, 1.0f / 30, 1.0f / 60 }) {
        CAPTURE(delta);
        World world;
        rmp::Object &prey = world.spawn({ .position = { 67, 0 } });
        rmp::Object &hunter = world.spawn();
        hunter.add<Patrol>({ .waypoints = { { 0, 0 } } });
        hunter.add<Chase>(
            { .target = prey.handle<>(), .speed = 120, .lose_after = 0.1f });
        for (int i = 0; i < static_cast<int>(1 / delta); ++i) frame(world, delta);
        CHECK(hunter.position.x > 60);
        prey.destroy();
        for (int i = 0; i < static_cast<int>(1.5f / delta); ++i) frame(world, delta);
        CHECK(distance(hunter.position, { 0, 0 }) <= 2);
        CHECK(hunter.enabled<Patrol>());
    }
}

TEST_CASE_FIXTURE(Fixture, "Chase: a wall's corner is wall") {
    // Issue #138. The line of sight was looked at every quarter of a cell, and what it
    // crossed between two looks was not there.
    World world;
    give_ldtk(world.map, { .rows = { "....", ".#..", "...." } });
    REQUIRE(world.map.solid_at({ 16.5f, 16.5f }));
    struct Line {
        Vector2 a, b;
        bool seen;
    };
    for (const Line &line : {
             Line{ { 13, 20 }, { 20, 13 }, false }, // through the corner, half a unit in
             Line{ { 13, 18.9f }, { 18.9f, 13 }, true }, // by it, a twentieth outside
             Line{ { 13, 19.1f }, { 19.1f, 13 }, false },
             Line{ { 28, 13 }, { 35, 20 }, false }, // the other three
             Line{ { 13, 28 }, { 20, 35 }, false },
             Line{ { 35, 28 }, { 28, 35 }, false },
             Line{ { 8, 16 }, { 40, 16 }, true }, // along its face
             Line{ { 8, 16.1f }, { 40, 16.1f }, false },
             Line{ { 8, 32 }, { 40, 32 }, true },
             Line{ { 8, 31.9f }, { 40, 31.9f }, false },
             Line{ { 16, 8 }, { 16, 40 }, true },
             Line{ { 32, 8 }, { 32, 40 }, true },
             Line{ { 13, 19 }, { 19, 13 }, true }, // over the very corner
         }) {
        for (const bool back : { false, true }) {
            CAPTURE(line.a.x);
            CAPTURE(line.a.y);
            CAPTURE(line.b.x);
            CAPTURE(line.b.y);
            CAPTURE(back);
            rmp::Object &watcher = world.spawn({ .position = back ? line.b : line.a });
            const rmp::Object &other =
                world.spawn({ .position = back ? line.a : line.b });
            const auto &eyes = watcher.add<Chase>(
                { .target = other.handle<>(), .speed = 0, .sight = 0 });
            rmp::objects::detail::update_behaviors(watcher, 0);
            CHECK(eyes.sees() == line.seen);
        }
    }
    // Two walls that touch by their corners have nothing to look through between them.
    World joint;
    give_ldtk(joint.map, { .rows = { ".#..", "#...", "...." } });
    rmp::Object &watcher = joint.spawn({ .position = { 8, 8 } });
    const rmp::Object &other = joint.spawn({ .position = { 24, 24 } });
    const auto &eyes =
        watcher.add<Chase>({ .target = other.handle<>(), .speed = 0, .sight = 0 });
    rmp::objects::detail::update_behaviors(watcher, 0);
    CHECK_FALSE(eyes.sees());
}

// ---------------------------------------------------------------------------
// StateMachine
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "StateMachine: initial, transitions, go(), and what each enables") {
    World world;
    rmp::Object &enemy = box(world, { 0, 0 }, { 8, 8 });
    enemy.add<Counter>();
    enemy.add<Other>();
    bool alarmed = false;
    std::vector<std::string> said;
    enemy.add<StateMachine>({
        .states = {},
        .initial = "idle",
    });
    const auto machine = enemy.get<StateMachine>();
    machine->states.push_back(State{ .name = "patrol", .enables = kinds<Counter>() });
    machine->states.push_back(
        State{ .name = "idle",
               .on_enter = [&](rmp::Object &) { said.emplace_back("enter idle"); },
               .on_exit = [&](rmp::Object &) { said.emplace_back("exit idle"); } });
    machine->states.push_back(
        State{ .name = "chase",
               .on_enter = [&](rmp::Object &) { said.emplace_back("enter chase"); },
               .on_update = [&](rmp::Object &, float) { said.emplace_back("chasing"); },
               .enables = kinds<Other>() });
    machine->transitions.push_back(Transition{
        .from = "idle", .to = "chase", .when = [&](rmp::Object &) { return alarmed; } });
    machine->transitions.push_back(Transition{
        .to = "patrol", .when = [&](rmp::Object &self) {
            return self.get<StateMachine>()->seconds_in_state() > 0.5f && !alarmed;
        } });
    CHECK(machine->state().empty());
    frame(world);
    CHECK(machine->state() == "idle");
    CHECK_FALSE(enemy.enabled<Counter>());
    CHECK_FALSE(enemy.enabled<Other>());
    alarmed = true;
    frame(world);
    CHECK(machine->state() == "chase");
    CHECK(enemy.enabled<Other>());
    CHECK_FALSE(enemy.enabled<Counter>());
    CHECK(
        said ==
        std::vector<std::string>{ "enter idle", "exit idle", "enter chase", "chasing" });
    alarmed = false;
    frames(world, 40);
    CHECK(machine->state() == "patrol");
    CHECK(enemy.enabled<Counter>());
    CHECK_FALSE(enemy.enabled<Other>());
    machine->go("idle");
    frame(world);
    CHECK(machine->state() == "idle");
    CHECK(machine->seconds_in_state() == doctest::Approx(STEP));
    machine->go("nowhere");
    frame(world);
    CHECK(machine->state() == "idle");
}

TEST_CASE_FIXTURE(
    Fixture, "StateMachine: no states does nothing; an unknown initial is the first") {
    World world;
    rmp::Object &a = box(world, { 0, 0 }, { 8, 8 });
    a.add<StateMachine>();
    frame(world);
    CHECK(a.get<StateMachine>()->state().empty());
    rmp::Object &b = box(world, { 50, 0 }, { 8, 8 });
    b.add<StateMachine>({ .initial = "missing" });
    b.get<StateMachine>()->states.push_back(State{ .name = "first" });
    frame(world);
    CHECK(b.get<StateMachine>()->state() == "first");
}

TEST_CASE_FIXTURE(Fixture, "StateMachine: what a state asks for is the next update's") {
    // Issue #151. go() from the first state's on_enter was taken in the same update,
    // and that state was never the state of any frame; from any other it was not.
    World world;
    rmp::Object &o = box(world, { 0, 0 }, { 8, 8 });
    o.add<StateMachine>();
    const auto machine = o.get<StateMachine>();
    std::vector<std::string> said;
    const auto on_to = [&said](const std::string &name, const std::string &next) {
        return State{
            .name = name,
            .on_enter =
                [&said, name, next](rmp::Object &self) {
                    said.push_back("in " + name);
                    if (!next.empty()) self.get<StateMachine>()->go(next);
                },
            .on_update = [&said, name](rmp::Object &, float) { said.push_back(name); },
            .on_exit = [&said, name](rmp::Object &) { said.push_back("out " + name); }
        };
    };
    machine->states.push_back(on_to("A", "B"));
    machine->states.push_back(on_to("B", "C"));
    machine->states.push_back(on_to("C", ""));
    for (const std::string_view now : { "A", "B", "C", "C" }) {
        frame(world);
        CHECK(machine->state() == now);
    }
    CHECK(said ==
          std::vector<std::string>{ "in A", "A", "out A", "in B", "B", "out B", "in C",
                                    "C", "C" });
    // Asked for before there was a state at all, it is still where it goes.
    rmp::Object &other = box(world, { 50, 0 }, { 8, 8 });
    other.add<StateMachine>();
    other.get<StateMachine>()->states.push_back(on_to("X", ""));
    other.get<StateMachine>()->states.push_back(on_to("Y", ""));
    other.get<StateMachine>()->go("Y");
    frame(world);
    CHECK(other.get<StateMachine>()->state() == "Y");
}

TEST_CASE_FIXTURE(Fixture, "StateMachine: an object that is gone enters no state") {
    // Issue #150. on_exit was the end of it, and the next state began all the same:
    // its sound, its spawn, for nobody.
    enum class Ends { DESTROYED, REMOVED, REPLACED };
    for (const Ends ends : { Ends::DESTROYED, Ends::REMOVED, Ends::REPLACED }) {
        for (const bool from_enter : { false, true }) {
            CAPTURE(static_cast<int>(ends));
            CAPTURE(from_enter);
            World world;
            rmp::Object &o = box(world, { 0, 0 }, { 8, 8 });
            std::vector<std::string> said;
            const auto end = [&said, ends](rmp::Object &self) {
                said.emplace_back("end");
                if (ends == Ends::DESTROYED) self.destroy();
                if (ends == Ends::REMOVED) self.remove<StateMachine>();
                if (ends == Ends::REPLACED) self.add<StateMachine>();
            };
            o.add<StateMachine>();
            const auto machine = o.get<StateMachine>();
            State live{ .name = "live" };
            State next{ .name = "next" };
            if (from_enter) {
                next.on_enter = end;
            } else {
                live.on_exit = end;
                next.on_enter = [&said](rmp::Object &) { said.emplace_back("enter"); };
            }
            next.on_update = [&said](rmp::Object &, float) { said.emplace_back("next"); };
            machine->states.push_back(std::move(live));
            machine->states.push_back(std::move(next));
            // Two ways on from there, and neither is taken.
            machine->transitions.push_back(
                Transition{ .to = "live", .when = [&said](rmp::Object &) {
                               said.emplace_back("asked");
                               return true;
                           } });
            machine->transitions.back().from = "next";
            frame(world);
            machine->go("next");
            frame(world);
            CHECK(said == std::vector<std::string>{ "end" });
        }
    }
    // A question that is the end of it, too.
    World world;
    rmp::Object &o = box(world, { 0, 0 }, { 8, 8 });
    int entered = 0;
    int left = 0;
    o.add<StateMachine>();
    const auto machine = o.get<StateMachine>();
    machine->states.push_back(
        State{ .name = "live", .on_exit = [&left](rmp::Object &) { ++left; } });
    machine->states.push_back(
        State{ .name = "next", .on_enter = [&entered](rmp::Object &) { ++entered; } });
    machine->transitions.push_back(
        Transition{ .to = "next", .when = [](rmp::Object &self) {
                       self.destroy();
                       return true;
                   } });
    frame(world);
    CHECK(entered == 0);
    CHECK(left == 0); // it was not moved out of the one it was in, either
    CHECK(world.object_count() == 0);
}

TEST_CASE_FIXTURE(Fixture,
                  "StateMachine: a question may write to the very list it is in") {
    World world;
    rmp::Object &o = box(world, { 0, 0 }, { 8, 8 });
    o.add<StateMachine>();
    const auto machine = o.get<StateMachine>();
    machine->states.push_back(State{ .name = "a" });
    machine->states.push_back(State{ .name = "b" });
    machine->transitions.push_back(
        Transition{ .to = "b", .when = [](rmp::Object &self) {
                       self.get<StateMachine>()->transitions.clear();
                       return true;
                   } });
    machine->transitions.push_back(
        Transition{ .to = "b", .when = [](rmp::Object &) { return true; } });
    frame(world);
    CHECK(machine->state() == "a"); // the way it was asked about is gone
    CHECK(machine->transitions.empty());
}

// ---------------------------------------------------------------------------
// From the editor
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "B::from(MapObject) reads the documented fields, and only those") {
    std::ifstream in(std::string(RMP_TEST_FIXTURES) + "ldtk/behaviors.ldtk",
                     std::ios::binary);
    const std::string text{ std::istreambuf_iterator<char>(in),
                            std::istreambuf_iterator<char>() };
    REQUIRE_FALSE(text.empty());
    World world;
    rmp::tilemap::detail::Access::adopt(
        world.map,
        rmp::tilemap::detail::parse_map(text.data(), static_cast<int>(text.size()),
                                        "behaviors.ldtk", ""));
    REQUIRE(world.map.valid());
    int seen = 0;
    world.map.on_object("Bat", [&](rmp::Scene &, const rmp::MapObject &o) {
        const Patrol p = Patrol::from(o);
        REQUIRE(p.waypoints.size() == 3);
        CHECK(p.waypoints[0].x == o.position.x);
        CHECK(p.waypoints[1].x - p.waypoints[0].x == doctest::Approx(3 * 16));
        CHECK(p.speed == 40);
        CHECK(p.wait == 0.5f);
        CHECK(p.ping_pong);
        ++seen;
    });
    world.map.on_object("Guard", [&](rmp::Scene &, const rmp::MapObject &o) {
        const Chase c = Chase::from(o);
        CHECK(c.speed == 90);
        CHECK(c.sight == 200);
        CHECK(c.fov == 120);
        ++seen;
    });
    world.map.on_object("Ring", [&](rmp::Scene &, const rmp::MapObject &o) {
        const Orbit r = Orbit::from(o);
        CHECK(r.radius == 30);
        CHECK(r.degrees_per_second == 45);
        CHECK(r.angle == 90);
        ++seen;
    });
    world.map.on_object("Turret", [&](rmp::Scene &, const rmp::MapObject &o) {
        const Shooter s = Shooter::from(o);
        CHECK(s.every == 1.5f);
        CHECK(s.speed == 200);
        CHECK(s.count == 3);
        CHECK(s.spread == 30);
        CHECK(s.rotate_per_shot == 10);
        CHECK(s.range == 150);
        ++seen;
    });
    world.map.on_object("Spike", [&](rmp::Scene &, const rmp::MapObject &o) {
        const Hitbox h = Hitbox::from(o);
        CHECK(h.damage == 2);
        CHECK(h.knockback == 300);
        ++seen;
    });
    world.map.on_object("Coin", [&](rmp::Scene &, const rmp::MapObject &o) {
        CHECK(Collectible::from(o).magnet == 40);
        ++seen;
    });
    world.map.on_object("Plain", [&](rmp::Scene &, const rmp::MapObject &o) {
        // No fields: every default, and a Patrol with no path walks the floor.
        CHECK(Patrol::from(o).waypoints.empty());
        CHECK(Patrol::from(o).speed == Patrol{}.speed);
        CHECK(Chase::from(o).sight == Chase{}.sight);
        CHECK(Orbit::from(o).radius == Orbit{}.radius);
        CHECK(Shooter::from(o).count == Shooter{}.count);
        CHECK(Hitbox::from(o).damage == Hitbox{}.damage);
        CHECK(Collectible::from(o).magnet == Collectible{}.magnet);
        CHECK(Talker::from(o).node == Talker{}.node);
        CHECK(Talker::from(o).range == Talker{}.range);
        ++seen;
    });
    world.map.on_object("Elder", [&](rmp::Scene &, const rmp::MapObject &o) {
        const Talker t = Talker::from(o);
        CHECK(t.dialogue == "elder.yarn");
        CHECK(t.node == "Greet");
        CHECK(t.range == 64);
        CHECK(t.once);
        ++seen;
    });
    world.map.spawn_objects(world);
    CHECK(seen == 8);
}

// ---------------------------------------------------------------------------
// Projectile at a wall
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture, "Projectile: destroy_on_wall ends it in a solid cell") {
    World world;
    give_map(world.map,
             {
                 "....#",
             });
    rmp::Object &shot = box(world, cell(0, 0), { 2, 2 });
    shot.add<Projectile>({ .destroy_on_wall = true });
    shot.velocity = { 120, 0 };
    rmp::Object &ghost = box(world, cell(0, 0), { 2, 2 });
    ghost.collision_layer = 0;
    ghost.collision_mask = 0;
    ghost.add<Projectile>();
    ghost.velocity = { 120, 0 };
    const rmp::Handle<> shot_left = shot.handle<>();
    frames(world, 30);
    CHECK_FALSE(shot_left);
    CHECK(ghost.alive());
}

// ---------------------------------------------------------------------------
// What the property found
// ---------------------------------------------------------------------------

TEST_CASE_FIXTURE(Fixture,
                  "found: a snap that is not a number leaves the position alone") {
    World world;
    rmp::Object &tile = box(world, { 10, 20 }, { 10, 10 });
    tile.add<Draggable>({ .snap = { std::numeric_limits<float>::infinity(), 1e-42f },
                          .return_if_rejected = false });
    drag(tile, { 3, 3 });
    frame(world);
    let_go();
    frame(world);
    CHECK(std::isfinite(tile.position.x));
    CHECK(std::isfinite(tile.position.y));
}

TEST_CASE_FIXTURE(Fixture, "found: a vanish of a denormal's length is no infinite rise") {
    World world;
    rmp::Object &coin = box(world, { 0, 0 }, { 8, 8 });
    coin.add<Collectible>({ .vanish_seconds = 1e-42f });
    box(world, { 2, 0 }, { 8, 8 });
    frame(world);
    CHECK(std::isfinite(coin.velocity.y));
}

TEST_CASE_FIXTURE(Fixture,
                  "found: a clearance wider than any map is searched in bounded time") {
    World world;
    give_map(world.map, { "....", ".#..", "...." });
    // Every cell is too near the wall but the two ends: no way between them.
    CHECK(rmp::find_path(world.map, cell(0, 0), cell(3, 2),
                         { .clearance = std::numeric_limits<float>::max() })
              .empty());
}

// ---------------------------------------------------------------------------
// Talker
// ---------------------------------------------------------------------------

namespace {

// talk.yarn, as the embedded build would hand it over: no file needed.
struct EmbeddedTalk {
    std::vector<std::uint8_t> bytes;
    std::vector<rmp::dialogue::detail::Embedded> table;
    EmbeddedTalk() {
        const std::vector<rmp::yarn::Source> sources{
            { "talk.yarn",
              "title: Start\n---\nMika: Hi!\n===\ntitle: Later\n---\nMika: "
              "Again?\n===\n" }
        };
        bytes = rmp::yarn::to_bytes(rmp::yarn::compile(sources).program);
        table = { { "talk.yarn", bytes } };
        rmp::dialogue::detail::set_embedded(table);
    }
    ~EmbeddedTalk() { rmp::dialogue::detail::set_embedded({}); }
    EmbeddedTalk(const EmbeddedTalk &) = delete;
    EmbeddedTalk &operator=(const EmbeddedTalk &) = delete;
};

} // namespace

TEST_CASE_FIXTURE(Fixture, "Talker: on_load comes once, before the first line") {
    const std::vector<rmp::yarn::Source> sources{
        { "bound.yarn",
          "title: Start\n---\n<<declare $gold = 0>>\nYou have {$gold}.\n===\n" }
    };
    const std::vector<std::uint8_t> bytes =
        rmp::yarn::to_bytes(rmp::yarn::compile(sources).program);
    const std::vector<rmp::dialogue::detail::Embedded> table{ { "bound.yarn", bytes } };
    rmp::dialogue::detail::set_embedded(table);
    World world;
    const rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    rmp::Object &npc = box(world, { 10, 0 }, { 10, 10 });
    int gold = 7;
    int loads = 0;
    std::string said;
    npc.add<Talker>({ .dialogue = "bound.yarn",
                      .player = hero.handle<>(),
                      .action = "",
                      .on_load =
                          [&](rmp::Dialogue &d) {
                              ++loads;
                              d.bind("$gold", gold);
                          },
                      .on_talk = [&](rmp::Dialogue &d) { said = d.line().text; } });
    frame(world);
    CHECK(loads == 1);
    CHECK(said == "You have 7.");
    rmp::dialogue::detail::set_embedded({});
}

TEST_CASE_FIXTURE(Fixture,
                  "Talker: in range, on its action, it starts the conversation") {
    const EmbeddedTalk embedded;
    World world;
    rmp::input::action("interact", KEY_E);
    rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    rmp::Object &npc = box(world, { 100, 0 }, { 10, 10 });
    int talks = 0;
    int done = 0;
    std::string said;
    npc.add<Talker>({ .dialogue = "talk.yarn",
                      .range = 30,
                      .player = hero.handle<>(),
                      .on_talk =
                          [&](rmp::Dialogue &d) {
                              ++talks;
                              said = d.line().text;
                          },
                      .on_done = [&] { ++done; } });
    fake.devices.keys[KEY_E] = true;
    frame(world);
    fake.devices.keys[KEY_E] = false;
    CHECK(talks == 0); // too far
    CHECK_FALSE(npc.get<Talker>()->in_range());
    hero.position = { 80, 0 };
    frame(world);
    CHECK(npc.get<Talker>()->in_range());
    CHECK(talks == 0); // near, not asked
    fake.devices.keys[KEY_E] = true;
    frame(world);
    fake.devices.keys[KEY_E] = false;
    CHECK(talks == 1);
    CHECK(said == "Hi!");
    const auto t = npc.get<Talker>();
    CHECK(t->talking());
    t->conversation().advance();
    frame(world);
    CHECK_FALSE(t->talking());
    CHECK(done == 1);
    // Again: not once, so it talks again.
    fake.devices.keys[KEY_E] = true;
    frame(world);
    CHECK(talks == 2);
}

TEST_CASE_FIXTURE(Fixture, "Talker: on arriving, once, from the editor's fields") {
    const EmbeddedTalk embedded;
    World world;
    rmp::Object &hero = box(world, { 0, 0 }, { 10, 10 });
    rmp::Object &npc = box(world, { 20, 0 }, { 10, 10 });
    int talks = 0;
    std::string said;
    npc.add<Talker>({ .dialogue = "talk.yarn",
                      .node = "Later",
                      .player = hero.handle<>(),
                      .action = "",
                      .once = true,
                      .on_talk = [&](rmp::Dialogue &d) {
                          ++talks;
                          said = d.line().text;
                      } });
    frame(world);
    CHECK(talks == 1);
    CHECK(said == "Again?");
    npc.get<Talker>()->conversation().stop();
    hero.position = { 500, 0 };
    frames(world, 2);
    hero.position = { 0, 0 };
    frames(world, 2);
    CHECK(talks == 1); // once
    // A node that is not there starts nothing.
    rmp::Object &mute = box(world, { 0, 0 }, { 10, 10 });
    mute.add<Talker>({ .dialogue = "talk.yarn",
                       .node = "Nowhere",
                       .player = hero.handle<>(),
                       .action = "",
                       .on_talk = [&](rmp::Dialogue &) { ++talks; } });
    frame(world);
    CHECK(talks == 1);
    CHECK_FALSE(mute.get<Talker>()->talking());
    // No player: nobody to be near.
    rmp::Object &lonely = box(world, { 0, 0 }, { 10, 10 });
    lonely.add<Talker>({ .dialogue = "talk.yarn" });
    frame(world);
    CHECK_FALSE(lonely.get<Talker>()->in_range());
}

TEST_CASE_FIXTURE(Fixture, "a dead actor has no more animation rules") {
    bool called = false;
    World world;
    auto &actor = world.spawn();
    auto &animator = actor.add<Animator>();
    animator.rules.push_back({ .tag = "run", .when = [](rmp::Object &self) {
                                  self.destroy();
                                  return false;
                              } });
    animator.rules.push_back({ .tag = "idle", .when = [&](rmp::Object &) {
                                  called = true;
                                  return false;
                              } });
    frame(world);
    CHECK_FALSE(called);
}

TEST_CASE_FIXTURE(Fixture, "transition and exit callbacks can prune earlier entries") {
    World world;
    auto &machine = world.spawn().add<StateMachine>({ .initial = "idle" });
    machine.states.push_back({ .name = "intro" });
    machine.states.push_back({ .name = "idle", .on_exit = [&](rmp::Object &) {
                                  machine.states.erase(machine.states.begin());
                              } });
    machine.states.push_back({ .name = "chase" });
    machine.states.push_back({ .name = "dead" });
    machine.transitions.push_back({ .from = "chase", .to = "idle" });
    machine.transitions.push_back(
        { .from = "idle", .to = "chase", .when = [&](rmp::Object &) {
             machine.transitions.erase(machine.transitions.begin());
             return true;
         } });
    machine.transitions.push_back({ .from = "chase", .to = "dead" });
    frame(world);
    CHECK(machine.state() == "chase");
}

TEST_CASE_FIXTURE(Fixture, "automatic volleys at integral tick intervals") {
    for (const int hz : { 20, 60, 100, 120, 144 }) {
        World world;
        const auto &gun = world.spawn().add<Shooter>(
            { .automatic = true, .on_shoot = [](rmp::Scene &, Vector2, Vector2) {} });
        frames(world, hz + 1, 1.0f / static_cast<float>(hz));
        CHECK(gun.shots() == 5);
    }
}

TEST_CASE_FIXTURE(Fixture,
                  "a projectile delivers one hit even with a timer before Health") {
    for (const bool hitbox : { false, true }) {
        World world;
        auto &shot = box(world, { 42, 50 }, { 4, 4 });
        shot.collision_layer = 2;
        shot.velocity.x = 200;
        if (hitbox)
            shot.add<Hitbox>({ .damage = 2, .hits = 1, .destroy_on_hit = true });
        else
            shot.add<Projectile>();
        auto &player = box(world, { 50, 50 }, { 10, 10 });
        player.add<rmp::behavior::Timer>();
        const auto &hp = player.add<Health>({ .invulnerable_for = 0, .hurt_by = 2 });
        frame(world, 0.02f);
        CHECK(hp.hp == (hitbox ? 1 : 2));
    }
}

TEST_CASE_FIXTURE(Fixture, "a swept shot reaches a target before a wall only") {
    for (const bool stop : { false, true }) {
        int hits = 0;
        World world;
        give_map(world.map, { "..#.." });
        auto &shot = box(world, cell(0, 0), { 2, 2 });
        shot.velocity.x = 2048;
        shot.add<Projectile>({ .destroy_on_hit = false, .destroy_on_wall = stop });
        const auto handle = shot.handle<>();
        for (const int col : { 1, 3 }) {
            auto &target = box(world, cell(col, 0), { 2, 2 });
            target.on_collision([&](rmp::Object &, rmp::Object &) { ++hits; });
        }
        frame(world, 1.0f / 32);
        CHECK(hits == (stop ? 1 : 2));
        CHECK(static_cast<bool>(handle) == !stop);
    }
}

TEST_CASE_FIXTURE(Fixture, "a fast ball bounces on the near face of a paddle") {
    World world;
    auto &paddle = box(world, { 100, 100 }, { 4, 40 });
    paddle.solid = true;
    paddle.immovable = true;
    auto &ball = world.spawn({ .position = { 90, 100 }, .shape = rmp::circle(2) });
    ball.add<rmp::behavior::Ball>({ .speed = 512, .speed_up = 1 });
    ball.velocity.x = 512;
    frame(world, 1.0f / 32);
    CHECK(ball.position.x == doctest::Approx(96));
    CHECK(ball.velocity.x < 0);
}

TEST_CASE_FIXTURE(Fixture,
                  "Pathfind follows a fallback goal around a newly placed wall") {
    World world;
    give_map(world.map, { "...", "..." });
    auto &target = world.spawn({ .position = cell(2, 0) });
    auto &actor = box(world, cell(0, 0), { 2, 2 });
    actor.solid = true;
    const auto &path = actor.add<Pathfind>({ .target = target.handle<>(),
                                             .goal = cell(2, 0),
                                             .speed = 32,
                                             .diagonal = false,
                                             .repath_every = 0.0625f });
    frame(world, 1.0f / 32);
    target.destroy();
    give_map(world.map, { ".#.", "..." });
    frames(world, 160, 1.0f / 32);
    CHECK(path.arrived());
    CHECK(distance(actor.position, cell(2, 0)) < 0.01f);
}

TEST_CASE_FIXTURE(Fixture, "a long step does not skip a four-way turn") {
    World world;
    give_map(world.map, { ".#.", "..." });
    auto &actor = world.spawn({ .position = cell(0, 0) });
    actor.add<Pathfind>({ .goal = cell(2, 0), .speed = 1024, .diagonal = false });
    for (int i = 0; i < 6; ++i) {
        const Vector2 before = actor.position;
        frame(world, 1.0f / 32);
        CHECK_FALSE(world.map.solid_at(actor.position));
        CHECK((actor.position.x == before.x || actor.position.y == before.y));
    }
    CHECK(distance(actor.position, cell(2, 0)) < 0.01f);
}

TEST_CASE_FIXTURE(Fixture, "a removed animation rule cannot run its successor") {
    for (const bool detach : { false, true }) {
        World world;
        auto &actor = world.spawn();
        auto &animator = actor.add<Animator>();
        bool returned = false;
        animator.rules.push_back({ .tag = "run", .when = [&, detach](rmp::Object &self) {
                                      if (detach)
                                          self.remove<Animator>();
                                      else
                                          animator.rules.clear();
                                      returned = true;
                                      return true;
                                  } });
        frame(world);
        CHECK(returned);
        CHECK(actor.has<Animator>() == !detach);
        if (!detach) CHECK(animator.playing().empty());
    }
}

TEST_CASE_FIXTURE(Fixture, "a transition cannot enter an erased destination") {
    for (const bool during_exit : { false, true }) {
        World world;
        auto &machine = world.spawn().add<StateMachine>();
        machine.states.push_back({ .name = "idle", .on_exit = [&](rmp::Object &) {
                                      if (during_exit) machine.states.pop_back();
                                  } });
        machine.states.push_back({ .name = "run" });
        machine.transitions.push_back({ .to = "run", .when = [&](rmp::Object &) {
                                           if (!during_exit) machine.states.pop_back();
                                           return true;
                                       } });
        frame(world);
        CHECK(machine.state() == (during_exit ? "" : "idle"));
    }
}

TEST_CASE_FIXTURE(Fixture, "a contact remembers only the hitbox that was removed") {
    World world;
    const auto &plain = world.spawn();
    auto &armed = world.spawn();
    armed.add<Hitbox>();
    rmp::objects::detail::begin_contacts();
    armed.remove<Hitbox>();
    CHECK(rmp::objects::detail::came_with_hitbox(armed));
    CHECK_FALSE(rmp::objects::detail::came_with_hitbox(plain));
    rmp::objects::detail::end_contacts();
    CHECK_FALSE(rmp::objects::detail::came_with_hitbox(armed));
}

TEST_CASE_FIXTURE(Fixture, "projectiles check their starting cell and vertical speed") {
    World world;
    auto &shot = world.spawn();
    auto &motion = shot.add<Projectile>({ .speed = 60, .destroy_on_wall = true });
    shot.velocity.y = 1;
    motion._update(shot, STEP);
    CHECK(shot.velocity.y == 60);
    give_map(world.map, { ".#" });
    shot.position = cell(1, 0);
    motion._update(shot, STEP);
    CHECK_FALSE(shot.alive());
}

TEST_CASE_FIXTURE(Fixture, "a standalone animator can finish its rule list") {
    World world;
    auto &actor = world.spawn();
    Animator animator;
    int calls = 0;
    for (int i = 0; i < 2; ++i) {
        animator.rules.push_back({ .tag = "run", .when = [&](rmp::Object &) {
                                      ++calls;
                                      return false;
                                  } });
    }
    animator._late_update(actor, STEP);
    CHECK(calls == 2);
}

TEST_CASE_FIXTURE(Fixture, "only an active magnet can share a collector scan") {
    World world;
    auto &coin = box(world, { 0, 0 }, { 8, 8 });
    auto &pickup = coin.add<Collectible>({ .collected_by = 2, .vanish_seconds = 1 });
    CHECK_FALSE(rmp::objects::detail::only_magnet(coin));
    pickup.magnet = 50;
    CHECK(rmp::objects::detail::only_magnet(coin));
    coin.enable<Collectible>(false);
    CHECK_FALSE(rmp::objects::detail::only_magnet(coin));
    coin.enable<Collectible>(true);
    auto &player = box(world, { 1, 0 }, { 8, 8 });
    player.collision_layer = 2;
    frame(world);
    REQUIRE(pickup.collected());
    CHECK_FALSE(rmp::objects::detail::only_magnet(coin));
}

TEST_CASE_FIXTURE(Fixture, "a shallow hit keeps its normal step, a crossing lands") {
    for (const bool crosses : { false, true }) {
        World world;
        auto &paddle = box(world, { 100, 100 }, { 40, 4 });
        paddle.solid = true;
        paddle.immovable = true;
        auto &ball = world.spawn({ .position = { 100, 94 }, .shape = rmp::circle(2) });
        const float speed = crosses ? 512.0f : 96.0f;
        ball.add<rmp::behavior::Ball>({ .speed = speed, .speed_up = 1 });
        ball.velocity.y = speed;
        frame(world, 1.0f / 32);
        CHECK(ball.position.y == doctest::Approx(crosses ? 96 : 97));
        CHECK(ball.velocity.y < 0);
    }
}

TEST_CASE_FIXTURE(Fixture, "a diagonal shortcut must keep the requested clearance") {
    World world;
    give_map(world.map, { ".#.", "..." });
    auto &actor = world.spawn({ .position = cell(0, 0) });
    actor.add<Pathfind>({ .goal = cell(2, 0), .speed = 1024, .clearance = 2 });
    frame(world, 1.0f / 32);
    CHECK(actor.position.x == cell(0, 1).x);
    CHECK(actor.position.y == cell(0, 1).y);
}
