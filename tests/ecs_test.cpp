// ===========================================================================
// rmp::ecs without a window: the grid's pairs and queries against the plain
// loop over every box, move_box() against a solid rmp::Object on the same map,
// and a SpriteBatch's bookkeeping. What it draws is tests/ui_render_test.cpp's
// (it needs OpenGL); here a draw with no window must do nothing and say
// nothing.
// ===========================================================================

#include <doctest.h>

#include "../src/rmp/ecs/ecs_internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/tilemap/tilemap_internal.h"

#include <rmp/ecs.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/tilemap.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using rmp::ecs::Pair;

// Deterministic numbers for the boxes: the same every run, on every machine.
struct Lcg {
    std::uint64_t state = 1;
    std::uint32_t next() {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<std::uint32_t>(state >> 33);
    }
    float in(float lo, float hi) {
        return lo + (hi - lo) * static_cast<float>(next() % 100000) / 100000.0f;
    }
};

bool usable(const Rectangle &b) {
    return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.width) &&
        std::isfinite(b.height) && std::isfinite(b.x + b.width) &&
        std::isfinite(b.y + b.height) && b.width >= 0 && b.height >= 0;
}

bool overlap(const Rectangle &a, const Rectangle &b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&
        b.y < a.y + a.height;
}

// The plain way: every two boxes, in order -- with layers and masks when
// `filtered`.
std::vector<Pair> every_pair(const std::vector<Rectangle> &boxes, bool filtered = false,
                             const std::vector<unsigned> &layers = {},
                             const std::vector<unsigned> &masks = {}) {
    std::vector<Pair> out;
    for (std::uint32_t a = 0; a < boxes.size(); ++a) {
        for (std::uint32_t b = a + 1; b < boxes.size(); ++b) {
            if (filtered && (masks[a] & layers[b]) == 0 && (masks[b] & layers[a]) == 0)
                continue;
            if (usable(boxes[a]) && usable(boxes[b]) && overlap(boxes[a], boxes[b]))
                out.push_back(Pair{ a, b });
        }
    }
    return out;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> plain(std::span<const Pair> pairs) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    out.reserve(pairs.size());
    for (const Pair &p : pairs) out.emplace_back(p.a, p.b);
    return out;
}

std::vector<std::uint32_t> scan(const std::vector<Rectangle> &boxes, Rectangle area) {
    std::vector<std::uint32_t> out;
    if (!usable(area)) return out;
    for (std::uint32_t i = 0; i < boxes.size(); ++i) {
        if (usable(boxes[i]) && overlap(area, boxes[i])) out.push_back(i);
    }
    return out;
}

std::vector<std::uint32_t> scan(const std::vector<Rectangle> &boxes, Vector2 p) {
    std::vector<std::uint32_t> out;
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return out;
    for (std::uint32_t i = 0; i < boxes.size(); ++i) {
        const Rectangle &b = boxes[i];
        if (usable(b) && p.x >= b.x && p.x < b.x + b.width && p.y >= b.y &&
            p.y < b.y + b.height)
            out.push_back(i);
    }
    return out;
}

std::vector<Rectangle> scattered(Lcg &lcg, int count, float field, float most) {
    std::vector<Rectangle> boxes;
    boxes.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        boxes.push_back(Rectangle{ lcg.in(-field, field), lcg.in(-field, field),
                                   lcg.in(0, most), lcg.in(0, most) });
    }
    return boxes;
}

// A map from a picture: '#' a solid 16 px cell.
constexpr int CELL = 16;

rmp::Tilemap map_of(const std::vector<std::string> &rows) {
    auto data = std::make_unique<rmp::tilemap::detail::MapData>();
    data->tile_width = CELL;
    data->tile_height = CELL;
    rmp::tilemap::detail::Layer layer;
    layer.width = static_cast<int>(rows[0].size());
    layer.height = static_cast<int>(rows.size());
    layer.cell_width = CELL;
    layer.cell_height = CELL;
    layer.gids.assign(static_cast<std::size_t>(layer.width) *
                          static_cast<std::size_t>(layer.height),
                      0);
    for (const std::string &row : rows) {
        for (const char c : row) layer.solid_cells.push_back(c == '#');
    }
    data->layers.push_back(std::move(layer));
    rmp::Tilemap map;
    rmp::tilemap::detail::Access::adopt(
        map,
        rmp::tilemap::detail::MapPtr(data.release(), &rmp::tilemap::detail::free_map));
    return map;
}

std::vector<std::string> level() {
    return {
        // 0123456789abcdef
        "################", // 0
        "#..............#", // 1
        "#..............#", // 2
        "#.....###......#", // 3: a ledge
        "#..............#", // 4
        "#.........#....#", // 5: a pillar
        "#.........#....#", // 6
        "################", // 7: the floor's top is at y = 112
    };
}

class World : public rmp::Scene {
public:
    ~World() override { rmp::objects::detail::release_scene(*this); }
};

struct Fresh {
    Fresh() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
    }
    ~Fresh() {
        rmp::objects::detail::reset_for_tests();
        rmp::objects::detail::reset_behaviors_for_tests();
    }
    Fresh(const Fresh &) = delete;
    Fresh &operator=(const Fresh &) = delete;
};

constexpr float DELTA = 1.0f / 60;

// What one frame does to a solid object of `size` at `at` with `velocity`, on
// `rows`: the box it ends in, and which of its speeds the map stopped.
struct ObjectMove {
    Rectangle box{};
    bool stopped_x = false;
    bool stopped_y = false;
};

ObjectMove object_moves(const std::vector<std::string> &rows, Vector2 at, Vector2 size,
                        Vector2 velocity) {
    World world;
    world.map = map_of(rows);
    rmp::Object &o = world.spawn({ .position = at, .shape = rmp::rect(size) });
    o.solid = true;
    o.velocity = velocity;
    rmp::objects::detail::update(world, DELTA);
    return ObjectMove{ o.world_collider(), velocity.x != 0 && o.velocity.x == 0,
                       velocity.y != 0 && o.velocity.y == 0 };
}

Rectangle box_of(const std::vector<std::string> &rows, Vector2 at, Vector2 size) {
    World world;
    world.map = map_of(rows);
    const rmp::Object &o = world.spawn({ .position = at, .shape = rmp::rect(size) });
    return o.world_collider();
}

} // namespace

TEST_SUITE("ecs: grid") {
    TEST_CASE("a grid with nothing in it finds nothing") {
        rmp::ecs::Grid grid;
        CHECK(grid.pairs().empty());
        std::vector<std::uint32_t> out{ 7 };
        grid.query(Rectangle{ -1e9f, -1e9f, 2e9f, 2e9f }, out);
        CHECK(out.empty());
        out.push_back(7);
        grid.query(Vector2{ 0, 0 }, out);
        CHECK(out.empty());

        grid.build(std::span<const Rectangle>{});
        CHECK(grid.pairs().empty());
        const std::vector<Rectangle> one{ { 0, 0, 10, 10 } };
        grid.build(one);
        CHECK(grid.pairs().empty());
        grid.query(Vector2{ 5, 5 }, out);
        CHECK(out == std::vector<std::uint32_t>{ 0 });
    }

    TEST_CASE("a grid moved from answers nothing, and can be built again") {
        rmp::ecs::Grid grid;
        const std::vector<Rectangle> boxes{ { 0, 0, 10, 10 }, { 5, 5, 10, 10 } };
        grid.build(boxes);
        rmp::ecs::Grid taken(std::move(grid));
        CHECK(taken.pairs().size() == 1);
        // A moved-from object is valid but unspecified for the standard; ours
        // is empty, and building it again gives it its memory back.
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move): what a moved-from grid does is the case
        CHECK(grid.pairs().empty());
        std::vector<std::uint32_t> out{ 1 };
        // NOLINTNEXTLINE(bugprone-use-after-move,clang-analyzer-cplusplus.Move): the same
        grid.query(Rectangle{ 0, 0, 100, 100 }, out);
        CHECK(out.empty());
        grid.build(boxes);
        CHECK(grid.pairs().size() == 1);

        rmp::ecs::Grid assigned;
        assigned = std::move(taken);
        CHECK(assigned.pairs().size() == 1);
    }

    TEST_CASE("sharing an edge is not touching, as objects have it") {
        rmp::ecs::Grid grid;
        const std::vector<Rectangle> boxes{
            { 0, 0, 10, 10 }, // 0
            { 10, 0, 10, 10 }, // 1: flush with 0's right side
            { 0, 10, 10, 10 }, // 2: flush with 0's bottom
            { 9.5f, 9.5f, 1, 1 }, // 3: over the corner the three share
        };
        grid.build(boxes);
        CHECK(plain(grid.pairs()) ==
              std::vector<std::pair<std::uint32_t, std::uint32_t>>{
                  { 0, 3 }, { 1, 3 }, { 2, 3 } });
    }

    TEST_CASE("a box no number can place touches nothing, and is found by nothing") {
        constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
        constexpr float ENDLESS = std::numeric_limits<float>::infinity();
        constexpr float LARGEST = std::numeric_limits<float>::max();
        const std::vector<Rectangle> boxes{
            { 0, 0, 100, 100 }, // 0: everything below sits on it
            { NOT_A_NUMBER, 0, 10, 10 }, { 0, 0, ENDLESS, 10 },
            { 0, -ENDLESS, 10, 10 },     { 10, 10, -5, 10 }, // 4: a negative width
            { 10, 10, 10, -5 }, // 5: a negative height
            { LARGEST, 0, LARGEST, 10 }, // 6: its far side is past float's end
            { 20, 20, 10, 10 }, // 7: the one that is real
        };
        rmp::ecs::Grid grid;
        grid.build(boxes);
        CHECK(plain(grid.pairs()) ==
              std::vector<std::pair<std::uint32_t, std::uint32_t>>{ { 0, 7 } });
        std::vector<std::uint32_t> out;
        grid.query(Rectangle{ -1e30f, -1e30f, 2e30f, 2e30f }, out);
        CHECK(out == std::vector<std::uint32_t>{ 0, 7 });
        grid.query(Vector2{ 12, 12 }, out);
        CHECK(out == std::vector<std::uint32_t>{ 0 });
        // An area no number can place finds nothing either.
        out.push_back(9);
        grid.query(Rectangle{ NOT_A_NUMBER, 0, 10, 10 }, out);
        CHECK(out.empty());
        grid.query(Rectangle{ 50, 50, -10, -10 }, out);
        CHECK(out.empty());
        grid.query(Vector2{ ENDLESS, 0 }, out);
        CHECK(out.empty());
    }

    TEST_CASE("few boxes or many, each way a box can be no box is passed over") {
        // The first of the pair and the second, with the grid and with the plain loop.
        constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
        const std::vector<Rectangle> bad{ { NOT_A_NUMBER, 0, 10, 10 },
                                          { 0, NOT_A_NUMBER, 10, 10 },
                                          { 0, 0, NOT_A_NUMBER, 10 },
                                          { 0, 0, 10, NOT_A_NUMBER },
                                          { 8, 2, -5, 10 },
                                          { 2, 8, 10, -5 } };
        for (const std::size_t beside : { std::size_t{ 0 }, std::size_t{ 600 } }) {
            for (const Rectangle &no : bad) {
                for (const bool first : { true, false }) {
                    CAPTURE(beside);
                    CAPTURE(first);
                    const Rectangle good{ 0, 0, 10, 10 };
                    std::vector<Rectangle> boxes{ first ? no : good, first ? good : no };
                    for (std::size_t i = 0; i < beside; ++i) { // far, and apart
                        boxes.push_back(
                            Rectangle{ 1000 + static_cast<float>(i) * 20, 0, 10, 10 });
                    }
                    rmp::ecs::Grid grid;
                    grid.build(boxes);
                    CHECK(grid.pairs().empty());
                    std::vector<std::uint32_t> out;
                    grid.query(Rectangle{ -5, -5, 20, 20 }, out);
                    CHECK(out == std::vector<std::uint32_t>{ first ? 1u : 0u });
                    grid.query(Vector2{ 5, 5 }, out);
                    CHECK(out == std::vector<std::uint32_t>{ first ? 1u : 0u });
                }
            }
        }
    }

    TEST_CASE("a point that is no number, and one far on each side, hold nothing") {
        constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
        const std::vector<Rectangle> boxes{ { 0, 0, 10, 10 }, { 5, 5, 10, 10 } };
        rmp::ecs::Grid grid;
        grid.build(boxes);
        std::vector<std::uint32_t> out;
        for (const Vector2 point :
             { Vector2{ NOT_A_NUMBER, 5 }, Vector2{ 5, NOT_A_NUMBER }, Vector2{ -1, 5 },
               Vector2{ 5, -1 }, Vector2{ 15, 7 }, Vector2{ 7, 15 } }) {
            out.push_back(9);
            grid.query(point, out);
            CHECK(out.empty());
        }
        grid.query(Vector2{ 7, 7 }, out);
        CHECK(out == std::vector<std::uint32_t>{ 0, 1 });
    }

    TEST_CASE("two boxes further than an int counts cells, each way, among many near") {
        // As small as a float tells apart so far out, so that the average box, and the cell
        // with it, stays small and the place is past the last cell.
        constexpr float FAR = 1099511627776.0f; // 2^40
        constexpr float SMALL = 131072; // 2^17, the next float after it
        for (const Vector2 way :
             { Vector2{ 1, 0 }, Vector2{ -1, 0 }, Vector2{ 0, 1 }, Vector2{ 0, -1 } }) {
            CAPTURE(way.x);
            CAPTURE(way.y);
            const Vector2 at{ way.x * FAR, way.y * FAR };
            const Vector2 size{ way.x != 0 ? SMALL : 10, way.y != 0 ? SMALL : 10 };
            std::vector<Rectangle> boxes{ { at.x, at.y, size.x, size.y },
                                          { at.x, at.y, size.x, size.y } };
            for (int i = 0; i < 600; ++i) {
                boxes.push_back(Rectangle{ static_cast<float>(i) * 20, 0, 10, 10 });
            }
            rmp::ecs::Grid grid;
            grid.build(boxes);
            CHECK(plain(grid.pairs()) ==
                  std::vector<std::pair<std::uint32_t, std::uint32_t>>{ { 0, 1 } });
            std::vector<std::uint32_t> out;
            grid.query(at, out);
            CHECK(out == std::vector<std::uint32_t>{ 0, 1 });
            grid.query(Vector2{ 25, 5 }, out);
            CHECK(out == std::vector<std::uint32_t>{ 3 });
        }
    }

    TEST_CASE("boxes too far for any cell to be counted are found all the same") {
        // Two that touch where no int counts the cells between there and here, and one
        // that is here.
        const std::vector<Rectangle> boxes{ { 1e30f, 0, 1e29f, 10 },
                                            { 0, 0, 10, 10 },
                                            { 1.05e30f, 5, 1e29f, 10 } };
        rmp::ecs::Grid grid;
        grid.build(boxes);
        CHECK(plain(grid.pairs()) ==
              std::vector<std::pair<std::uint32_t, std::uint32_t>>{ { 0, 2 } });
        std::vector<std::uint32_t> out{ 9 };
        grid.query(Rectangle{ 1.06e30f, 6, 1e28f, 1 }, out);
        CHECK(out == std::vector<std::uint32_t>{ 0, 2 });
        grid.query(Vector2{ 5, 5 }, out);
        CHECK(out == std::vector<std::uint32_t>{ 1 });
        grid.query(Rectangle{ 20, 20, 5, 5 }, out);
        CHECK(out.empty());
    }

    TEST_CASE("the grid's pairs are the plain loop's, whatever the boxes") {
        struct Field {
            std::string_view what;
            int count;
            float field;
            float most;
        };
        // Small boxes over a wide field (the grid's case), boxes as big as the
        // field (every cell crowded: the loop's), a few boxes far apart (the
        // cells doubled until they fit), and the crowd of a dense scene.
        const std::vector<Field> fields{
            { "scattered", 2000, 2000, 30 },
            { "crowded", 300, 100, 200 },
            { "far apart", 60, 1e7f, 50 },
            { "dense", 3000, 400, 12 },
        };
        Lcg lcg;
        rmp::ecs::Grid grid; // one grid, built again for each: what a game does
        for (const Field &f : fields) {
            CAPTURE(f.what);
            const std::vector<Rectangle> boxes = scattered(lcg, f.count, f.field, f.most);
            grid.build(boxes);
            const std::vector<Pair> expected = every_pair(boxes);
            CHECK(plain(grid.pairs()) == plain(expected));
            // Asked twice, the same span: found once.
            CHECK(grid.pairs().data() == grid.pairs().data());
        }
    }

    TEST_CASE("every box in one place: the loop, and the same pairs") {
        const std::vector<Rectangle> boxes(64, Rectangle{ 5, 5, 3, 3 });
        rmp::ecs::Grid grid;
        grid.build(boxes);
        CHECK(grid.pairs().size() == 64 * 63 / 2);
        CHECK(plain(grid.pairs()) == plain(every_pair(boxes)));
    }

    TEST_CASE(
        "layers and masks: two boxes meet when either one's mask has the other's layer") {
        const std::vector<Rectangle> boxes(5, Rectangle{ 0, 0, 10, 10 });
        //                                  0   1   2   3   4
        const std::vector<unsigned> layers{ 1, 2, 4, 1, 8 };
        const std::vector<unsigned> masks{ 2, 0, 1, 0, 0 };
        rmp::ecs::Grid grid;
        grid.build(boxes, layers, masks);
        // 0 sees 1 (mask 2), 2 sees 0 and 3 (mask 1); 1, 3 and 4 see nobody,
        // and 4's layer is in nobody's mask.
        CHECK(plain(grid.pairs()) ==
              std::vector<std::pair<std::uint32_t, std::uint32_t>>{
                  { 0, 1 }, { 0, 2 }, { 2, 3 } });

        // No mask meets a layer at all: no pair, without looking at one.
        const std::vector<unsigned> none(5, 0);
        grid.build(boxes, layers, none);
        CHECK(grid.pairs().empty());

        // Shorter spans give the boxes past them 0: box 2 has no layer and no
        // mask, so only 0 and 1 meet.
        const std::vector<unsigned> two_layers{ 1, 1 };
        const std::vector<unsigned> two_masks{ 1, 0 };
        grid.build(boxes, two_layers, two_masks);
        CHECK(plain(grid.pairs()) ==
              std::vector<std::pair<std::uint32_t, std::uint32_t>>{ { 0, 1 } });

        // Built again without layers: everybody meets everybody.
        grid.build(boxes);
        CHECK(grid.pairs().size() == 10);
    }

    // examples/ecs/02_flecs built its grid before the move: a tick late.
    TEST_CASE("a grid is of where the boxes were when it was built") {
        constexpr float TICK = 1.0f / 60;
        std::vector<Rectangle> boxes{ { 100, 50, 5, 5 }, { 106, 50, 5, 5 } };
        rmp::ecs::Grid before;
        before.build(boxes);
        boxes[0].x += 50 * TICK; // towards each other, 50 pixels a second each
        boxes[1].x -= 50 * TICK;
        CHECK(CheckCollisionRecs(boxes[0], boxes[1]));
        CHECK(before.pairs().empty());
        rmp::ecs::Grid after;
        after.build(boxes);
        REQUIRE(after.pairs().size() == 1);
        CHECK(after.pairs()[0].a == 0);
        CHECK(after.pairs()[0].b == 1);
    }

    TEST_CASE("layers in a crowd: the grid's pairs are the plain loop's") {
        Lcg lcg{ 7 };
        const std::vector<Rectangle> boxes = scattered(lcg, 2500, 1500, 25);
        std::vector<unsigned> layers;
        std::vector<unsigned> masks;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            layers.push_back(1U << (lcg.next() % 4));
            masks.push_back(lcg.next() % 3 == 0 ? (lcg.next() % 16) : 0);
        }
        rmp::ecs::Grid grid;
        grid.build(boxes, layers, masks);
        CHECK(plain(grid.pairs()) == plain(every_pair(boxes, true, layers, masks)));
    }

    TEST_CASE("a query finds what overlaps an area, or holds a point, in index order") {
        Lcg lcg{ 3 };
        const std::vector<Rectangle> boxes = scattered(lcg, 1500, 1000, 40);
        rmp::ecs::Grid grid;
        grid.build(boxes);
        std::vector<std::uint32_t> out;
        for (int i = 0; i < 200; ++i) {
            const Rectangle area{ lcg.in(-1200, 1200), lcg.in(-1200, 1200),
                                  lcg.in(0, 400), lcg.in(0, 400) };
            grid.query(area, out);
            CHECK(out == scan(boxes, area));
            const Vector2 point{ lcg.in(-1100, 1100), lcg.in(-1100, 1100) };
            grid.query(point, out);
            CHECK(out == scan(boxes, point));
        }
        // An area wider than every cell an int counts, and one past the grid.
        grid.query(Rectangle{ -1e30f, -1e30f, 2e30f, 2e30f }, out);
        CHECK(out.size() == boxes.size());
        grid.query(Rectangle{ 1e20f, 1e20f, 10, 10 }, out);
        CHECK(out.empty());
        grid.query(Rectangle{ -1e20f, -1e20f, 10, 10 }, out);
        CHECK(out.empty());
    }

    TEST_CASE(
        "a point on a box's left or top edge is in it; on its right or bottom, not") {
        const std::vector<Rectangle> boxes{ { 10, 20, 30, 40 } };
        rmp::ecs::Grid grid;
        grid.build(boxes);
        std::vector<std::uint32_t> out;
        const auto in = [&](Vector2 p) {
            grid.query(p, out);
            return out.size() == 1;
        };
        CHECK(in({ 10, 20 }));
        CHECK(in({ 39.99f, 59.99f }));
        CHECK_FALSE(in({ 40, 30 }));
        CHECK_FALSE(in({ 20, 60 }));
        CHECK_FALSE(in({ 9.99f, 30 }));
        // A box with no area holds no point, even its own corner.
        const std::vector<Rectangle> flat{ { 10, 20, 0, 0 } };
        grid.build(flat);
        CHECK_FALSE(in({ 10, 20 }));
        // ... but an area over it overlaps it, as objects' boxes do.
        grid.query(Rectangle{ 0, 0, 30, 30 }, out);
        CHECK(out.size() == 1);
    }

    TEST_CASE("eight threads query one grid at once, and each gets the scan's answer") {
        // query() writes nothing but its own vector (rmp/ecs.h): a thousand
        // units' perception spread over a scheduler's workers. A query used
        // to stamp the boxes it saw into the grid, a write two threads made at
        // once; ThreadSanitizer's nightly run (rmp ci nightly tsan) is what
        // sees that race, and this is the test it runs.
        Lcg lcg{ 17 };
        const std::vector<Rectangle> boxes = scattered(lcg, 3000, 1500, 40);
        rmp::ecs::Grid grid;
        grid.build(boxes);
        std::vector<Rectangle> areas;
        std::vector<Vector2> points;
        for (int i = 0; i < 400; ++i) {
            areas.push_back({ lcg.in(-1600, 1600), lcg.in(-1600, 1600), lcg.in(0, 300),
                              lcg.in(0, 300) });
            points.push_back({ lcg.in(-1500, 1500), lcg.in(-1500, 1500) });
        }
        std::vector<std::vector<std::uint32_t>> want_areas;
        std::vector<std::vector<std::uint32_t>> want_points;
        for (std::size_t i = 0; i < areas.size(); ++i) {
            want_areas.push_back(scan(boxes, areas[i]));
            want_points.push_back(scan(boxes, points[i]));
        }
        constexpr int THREADS = 8;
        std::vector<int> wrong(THREADS, 0);
        std::vector<int> found(THREADS, 0);
        {
            std::vector<std::jthread> workers;
            workers.reserve(THREADS);
            for (int w = 0; w < THREADS; ++w) {
                workers.emplace_back([&, w] {
                    const rmp::ecs::Grid &shared = grid;
                    std::vector<std::uint32_t> out;
                    for (std::size_t round = 0; round < 3; ++round) {
                        for (auto i = static_cast<std::size_t>(w); i < areas.size();
                             ++i) {
                            shared.query(areas[i], out);
                            if (out != want_areas[i])
                                ++wrong[static_cast<std::size_t>(w)];
                            found[static_cast<std::size_t>(w)] +=
                                static_cast<int>(out.size());
                            shared.query(points[i], out);
                            if (out != want_points[i])
                                ++wrong[static_cast<std::size_t>(w)];
                        }
                    }
                });
            }
        }
        for (int w = 0; w < THREADS; ++w) {
            CAPTURE(w);
            CHECK(wrong[static_cast<std::size_t>(w)] == 0);
            CHECK(found[static_cast<std::size_t>(w)] > 0);
        }
    }

    TEST_CASE("a box over many cells is found once by an area over many of them") {
        // The corner rule: a box is taken in the first cell its span and the
        // area's share, never in each cell it sits in.
        std::vector<Rectangle> boxes;
        boxes.reserve(201);
        for (int i = 0; i < 200; ++i) {
            const int row = i / 20;
            boxes.push_back(
                { static_cast<float>(i % 20) * 10, static_cast<float>(row * 10), 4, 4 });
        }
        boxes.push_back({ -5, -5, 500, 500 }); // 200: over every cell there is
        rmp::ecs::Grid grid;
        grid.build(boxes);
        std::vector<std::uint32_t> out;
        for (const Rectangle area :
             { Rectangle{ -100, -100, 1000, 1000 }, Rectangle{ 50, 50, 30, 30 },
               Rectangle{ 150, 0, 500, 5 } }) {
            grid.query(area, out);
            CHECK(out == scan(boxes, area));
            CHECK(std::count(out.begin(), out.end(), 200U) == 1);
        }
    }

    TEST_CASE("a query and the pairs agree, asked in either order") {
        Lcg lcg{ 11 };
        const std::vector<Rectangle> boxes = scattered(lcg, 800, 500, 30);
        rmp::ecs::Grid first_query;
        first_query.build(boxes);
        std::vector<std::uint32_t> out;
        first_query.query(Rectangle{ 0, 0, 200, 200 }, out);
        const std::vector<std::uint32_t> before = out;
        rmp::ecs::Grid first_pairs;
        first_pairs.build(boxes);
        CHECK(plain(first_pairs.pairs()) == plain(first_query.pairs()));
        first_pairs.query(Rectangle{ 0, 0, 200, 200 }, out);
        CHECK(out == before);
    }
}

TEST_SUITE("ecs: move_box") {
    TEST_CASE("move_box moves a box as one frame moves a solid object") {
        // Every start on a lattice over the level -- in the air, against the
        // walls, inside the ledge and the pillar -- with every velocity, from
        // a crawl to faster than a cell a frame: the box move_box() gives is
        // the one the object ends in, and what stopped it is the speed the
        // object lost.
        const std::vector<std::string> rows = level();
        const rmp::Tilemap map = map_of(rows);
        const std::vector<Vector2> velocities{
            { 0, 0 },    { 90, 0 },    { -90, 0 },       { 0, 600 },
            { 0, -600 }, { 300, 300 }, { -300, 300 },    { 300, -300 },
            { 2400, 0 }, { 0, 3000 },  { -1500, -1500 }, { 37.5f, 1200 },
        };
        int compared = 0;
        int stopped = 0;
        for (int gx = 0; gx < 16; ++gx) {
            for (int gy = 0; gy < 8; ++gy) {
                const Vector2 at{ 4.0f + static_cast<float>(gx) * 15.25f,
                                  6.0f + static_cast<float>(gy) * 14.5f };
                for (const Vector2 &v : velocities) {
                    CAPTURE(at.x);
                    CAPTURE(at.y);
                    CAPTURE(v.x);
                    CAPTURE(v.y);
                    const Fresh fresh;
                    const Rectangle start = box_of(rows, at, { 10, 20 });
                    const ObjectMove object = object_moves(rows, at, { 10, 20 }, v);
                    const rmp::ecs::Moved moved = rmp::ecs::move_box(
                        map, start, Vector2{ v.x * DELTA, v.y * DELTA });
                    CHECK(moved.box.x == doctest::Approx(object.box.x).epsilon(1e-5));
                    CHECK(moved.box.y == doctest::Approx(object.box.y).epsilon(1e-5));
                    CHECK(moved.box.width == object.box.width);
                    CHECK(moved.box.height == object.box.height);
                    if (moved.buried) {
                        // A buried object stops dead; a box that did not move
                        // stopped nothing.
                        CHECK(moved.box.x == start.x);
                        CHECK(moved.box.y == start.y);
                        CHECK(map.solid_in(moved.box));
                        continue;
                    }
                    CHECK((moved.left || moved.right) == object.stopped_x);
                    CHECK((moved.floor || moved.ceiling) == object.stopped_y);
                    CHECK_FALSE(map.solid_in(moved.box));
                    ++compared;
                    if (object.stopped_x || object.stopped_y) ++stopped;
                }
            }
        }
        // The lattice reached the walls, the floor and the inside of the map.
        CHECK(compared > 1000);
        CHECK(stopped > 200);
    }

    TEST_CASE("move_box finds a corridor exactly as wide as the box") {
        // Issue #147, on a box: buried between two walls with its place beside it.
        const rmp::Tilemap shaft =
            map_of({ "##.##", "##.##", "##.##", "##.##", "##.##" });
        const rmp::Tilemap hall = map_of({ "#####", "#####", ".....", "#####", "#####" });
        for (int i = -112; i <= 112; ++i) {
            CAPTURE(i);
            const float off = static_cast<float>(i) / 16 + (i % 3 == 0 ? 0.0317f : 0);
            const rmp::ecs::Moved down =
                rmp::ecs::move_box(shaft, { 32 + off, 32, 16, 16 }, { 0, 1 });
            CHECK_FALSE(down.buried);
            CHECK_FALSE(shaft.solid_in(down.box));
            CHECK(down.box.x == doctest::Approx(32));
            CHECK(down.box.y == doctest::Approx(33));
            const rmp::ecs::Moved across =
                rmp::ecs::move_box(hall, { 32, 32 + off, 16, 16 }, { 1, 0 });
            CHECK_FALSE(across.buried);
            CHECK_FALSE(hall.solid_in(across.box));
            CHECK(across.box.x == doctest::Approx(33));
            CHECK(across.box.y == doctest::Approx(32));
        }
        // A hair wider than it, there is no place for it.
        const rmp::ecs::Moved wide =
            rmp::ecs::move_box(shaft, { 31, 32, 16.01f, 16 }, { 0, 1 });
        CHECK(wide.buried);
        CHECK(wide.box.x == 31);
        CHECK(wide.box.y == 32);
    }

    TEST_CASE("where a float has no place beside the wall, the box stays where it was") {
        // A thousand million away, a float goes 64 at a time: the way out is 10 long,
        // and nowhere the box can be put is out.
        auto data = std::make_unique<rmp::tilemap::detail::MapData>();
        constexpr float FAR = 1e9f;
        data->origin = Vector2{ FAR, FAR };
        data->tile_width = CELL;
        data->tile_height = CELL;
        rmp::tilemap::detail::Layer layer;
        layer.width = 1;
        layer.height = 1;
        layer.cell_width = CELL;
        layer.cell_height = CELL;
        layer.gids.assign(1, 0);
        layer.solid_cells = { true };
        data->layers.push_back(std::move(layer));
        rmp::Tilemap map;
        rmp::tilemap::detail::Access::adopt(
            map,
            rmp::tilemap::detail::MapPtr(data.release(),
                                         &rmp::tilemap::detail::free_map));
        const rmp::ecs::Moved m = rmp::ecs::move_box(map, { FAR, FAR, 10, 10 }, { 0, 0 });
        CHECK(m.buried);
        CHECK(m.box.x == FAR);
        CHECK(m.box.y == FAR);
    }

    TEST_CASE("the side that stopped it, and the contact") {
        const rmp::Tilemap map = map_of(level());
        // Falling onto the floor (its top at y = 112) from just above.
        rmp::ecs::Moved m = rmp::ecs::move_box(map, { 40, 80, 10, 20 }, { 0, 50 });
        CHECK(m.floor);
        CHECK_FALSE((m.ceiling || m.left || m.right || m.buried));
        CHECK(m.box.y + m.box.height == doctest::Approx(112).epsilon(1e-3));
        CHECK(m.box.x == 40);
        // Up into the ledge (row 3: its bottom at y = 64, columns 6-8).
        m = rmp::ecs::move_box(map, { 100, 70, 10, 20 }, { 0, -30 });
        CHECK(m.ceiling);
        CHECK(m.box.y == doctest::Approx(64).epsilon(1e-3));
        // Right into the pillar (column 10: its left side at x = 160).
        m = rmp::ecs::move_box(map, { 140, 82, 10, 20 }, { 40, 0 });
        CHECK(m.right);
        CHECK(m.box.x + m.box.width == doctest::Approx(160).epsilon(1e-3));
        // Left into the wall (column 0: its right side at x = 16).
        m = rmp::ecs::move_box(map, { 30, 40, 10, 20 }, { -40, 0 });
        CHECK(m.left);
        CHECK(m.box.x == doctest::Approx(16).epsilon(1e-3));
        // Both at once: along a floor and into a wall, x first.
        m = rmp::ecs::move_box(map, { 200, 90, 10, 20 }, { 60, 60 });
        CHECK(m.right);
        CHECK(m.floor);
        CHECK_FALSE(map.solid_in(m.box));
        // Ten thousand pixels in one move, 2000 steps: still the floor.
        m = rmp::ecs::move_box(map, { 40, 20, 10, 20 }, { 0, 10000 });
        CHECK(m.floor);
        CHECK(m.box.y + m.box.height == doctest::Approx(112).epsilon(1e-3));
    }

    TEST_CASE("a box that starts inside a wall comes out the shortest way, up on a tie") {
        const rmp::Tilemap map = map_of(level());
        // Two pixels into the floor: up and out, then the move.
        rmp::ecs::Moved m = rmp::ecs::move_box(map, { 40, 94, 10, 20 }, { 0, 0 });
        CHECK_FALSE(m.buried);
        CHECK(m.box.y + m.box.height == doctest::Approx(112).epsilon(1e-3));
        // Three pixels into the left wall: out to the right.
        m = rmp::ecs::move_box(map, { 13, 40, 10, 20 }, { 0, 0 });
        CHECK(m.box.x == doctest::Approx(16).epsilon(1e-3));
        // Halfway through the ledge (rows 48 to 64): 18 pixels up or 18 down,
        // and up wins the tie.
        m = rmp::ecs::move_box(map, { 115, 46, 10, 20 }, { 0, 0 });
        CHECK_FALSE(m.buried);
        CHECK(m.box.y == doctest::Approx(28).epsilon(1e-4));
        CHECK(m.box.x == 115);
    }

    TEST_CASE("4096 steps that round past float's end stop at its last place") {
        // property: ecs's counterexample (its fixed seed). Each step and their
        // sum were finite, and the steps added up in floats were not: x came
        // back -inf.
        for (const bool solid : { false, true }) {
            auto data = std::make_unique<rmp::tilemap::detail::MapData>();
            data->origin = Vector2{ -64, -64 };
            data->tile_width = 12;
            data->tile_height = 12;
            rmp::tilemap::detail::Layer layer;
            layer.width = 1;
            layer.height = 1;
            layer.cell_width = 12;
            layer.cell_height = 12;
            layer.gids.assign(1, 0);
            layer.solid_cells = { solid };
            data->layers.push_back(std::move(layer));
            rmp::Tilemap map;
            rmp::tilemap::detail::Access::adopt(
                map,
                rmp::tilemap::detail::MapPtr(data.release(),
                                             &rmp::tilemap::detail::free_map));
            const rmp::ecs::Moved m = rmp::ecs::move_box(
                map, { -1e30f, 0, 1.4013e-45f, std::numeric_limits<float>::max() },
                { -std::numeric_limits<float>::max(), -2.2e9f });
            CHECK(std::isfinite(m.box.x));
            CHECK(std::isfinite(m.box.y));
            CHECK(m.box.x < -1e38f);
        }
    }

    TEST_CASE("4096 steps at most: past them, a step is longer than a thin wall") {
        // Astra's case (rmp #119), and the limit rmp/ecs.h writes down: an 8 x 8
        // box steps at most 4 pixels on 16-pixel cells, 4096 steps a call. At
        // 16384 pixels the wall still stops it; at 262144 a step is 64 pixels,
        // longer than the wall is thick, and it is crossed. A move that long
        // is split into calls.
        const rmp::Tilemap map = map_of({ ".#...", ".#...", "....." });
        rmp::ecs::Moved m = rmp::ecs::move_box(map, { 0, 0, 8, 8 }, { 16384, 0 });
        CHECK(m.right);
        CHECK(m.box.x == doctest::Approx(8).epsilon(1e-4));
        m = rmp::ecs::move_box(map, { 0, 0, 8, 8 }, { 262144, 0 });
        CHECK_FALSE(m.right);
        CHECK(m.box.x == doctest::Approx(262144).epsilon(1e-5));
        // Split into calls of the limit, the same move stops at the wall.
        Rectangle box{ 0, 0, 8, 8 };
        bool stopped = false;
        for (int i = 0; i < 16 && !stopped; ++i) {
            m = rmp::ecs::move_box(map, box, { 16384, 0 });
            box = m.box;
            stopped = m.right;
        }
        CHECK(stopped);
        CHECK(box.x == doctest::Approx(8).epsilon(1e-4));
    }

    TEST_CASE("buried with no way out, the box stays where it is") {
        const rmp::Tilemap map =
            map_of({ "##########", "##########", "##########", "##########", "##########",
                     "##########", "##########", "##########" });
        const rmp::ecs::Moved m = rmp::ecs::move_box(map, { 70, 50, 10, 20 }, { 30, 30 });
        CHECK(m.buried);
        CHECK(m.box.x == 70);
        CHECK(m.box.y == 50);
        CHECK_FALSE((m.left || m.right || m.floor || m.ceiling));
    }

    TEST_CASE("with no map, or a box with no area, the box simply moves") {
        const rmp::Tilemap none;
        rmp::ecs::Moved m = rmp::ecs::move_box(none, { 1, 2, 10, 20 }, { 1000, -1000 });
        CHECK(m.box.x == 1001);
        CHECK(m.box.y == -998);
        CHECK_FALSE((m.left || m.right || m.floor || m.ceiling || m.buried));
        // A delta that is not a number moves nothing along its axis.
        m = rmp::ecs::move_box(none, { 1, 2, 10, 20 },
                               { std::numeric_limits<float>::quiet_NaN(), 5 });
        CHECK(m.box.x == 1);
        CHECK(m.box.y == 7);
        // A point through a wall: a box with no area is not stopped.
        const rmp::Tilemap map = map_of(level());
        m = rmp::ecs::move_box(map, { 40, 40, 0, 0 }, { 0, 500 });
        CHECK(m.box.y == 540);
        m = rmp::ecs::move_box(
            map, { 40, 40, std::numeric_limits<float>::quiet_NaN(), 10 }, { 5, 0 });
        CHECK(m.box.x == 45);
        m = rmp::ecs::move_box(
            map, { 40, 40, 10, std::numeric_limits<float>::quiet_NaN() }, { 5, 0 });
        CHECK(m.box.x == 45);
        // Nor does one that ends past float's end.
        constexpr float LARGEST = std::numeric_limits<float>::max();
        m = rmp::ecs::move_box(none, { LARGEST, 2, 10, 20 }, { LARGEST, 5 });
        CHECK(m.box.x == LARGEST);
        CHECK(m.box.y == 7);
        // On a map, a delta that is not a number moves nothing along its axis.
        m = rmp::ecs::move_box(map, { 40, 40, 10, 20 },
                               { std::numeric_limits<float>::infinity(), 10 });
        CHECK(m.box.x == 40);
        CHECK(m.box.y == 50);
    }
}

TEST_SUITE("ecs: sprite batch") {
    TEST_CASE("a batch keeps what it is given, in order, and its memory when cleared") {
        rmp::ecs::SpriteBatch batch;
        CHECK(batch.size() == 0);
        batch.reserve(100);
        batch.add({ .position = { 1, 2 } });
        batch.add({ .position = { 3, 4 }, .rotation = 45 });
        CHECK(batch.size() == 2);
        CHECK(batch.sprites()[1].rotation == 45);

        // append(): room at the end, written in place.
        const std::span<rmp::ecs::SpriteInstance> room = batch.append(3);
        CHECK(room.size() == 3);
        CHECK(batch.size() == 5);
        for (std::size_t i = 0; i < room.size(); ++i)
            room[i].position = Vector2{ static_cast<float>(i), 9 };
        CHECK(batch.sprites()[4].position.x == 2);
        CHECK(batch.sprites()[2].tint.a == 255); // a new one is a default one: WHITE
        CHECK(batch.append(0).empty());
        CHECK(batch.size() == 5);

        const rmp::ecs::SpriteBatch &seen = batch;
        CHECK(seen.sprites().size() == 5);
        CHECK(seen.sprites()[0].position.y == 2);

        const std::span<const rmp::ecs::SpriteInstance> kept = batch.sprites();
        batch.clear();
        CHECK(batch.size() == 0);
        batch.add({});
        CHECK(batch.sprites().data() == kept.data());
    }

    TEST_CASE("a sprite is the 48 bytes the GPU reads, in DrawTexturePro's order") {
        CHECK(sizeof(rmp::ecs::SpriteInstance) == 48);
        const rmp::ecs::SpriteInstance s{};
        CHECK(s.tint.r == 255);
        CHECK(s.tint.a == 255);
        CHECK(s.size.x == 0);
        CHECK(s.source.width == 0);
    }

    TEST_CASE("a batch moves, and drawing without a window does nothing") {
        rmp::ecs::SpriteBatch batch;
        batch.add({ .position = { 1, 2 } });
        rmp::ecs::SpriteBatch taken(std::move(batch));
        CHECK(taken.size() == 1);
        rmp::ecs::SpriteBatch assigned;
        assigned = std::move(taken);
        CHECK(assigned.size() == 1);

        // No window: nothing to draw with, and nothing reported (a unit test
        // fails on a report at its end).
        const Texture2D texture{};
        assigned.draw(texture);
        assigned.draw();
        const std::vector<rmp::ecs::SpriteInstance> mine(3);
        rmp::ecs::draw_sprites(texture, mine);
        rmp::ecs::draw_rects(mine);
        rmp::ecs::draw_sprites(texture, {});
        rmp::ecs::draw_rects({});
        // ... one by one too, the way with no instances.
        rmp::ecs::detail::draw_one_by_one_for_tests(true);
        assigned.draw(texture);
        assigned.draw();
        rmp::ecs::detail::draw_one_by_one_for_tests(false);
        CHECK(assigned.size() == 1);
    }
}
