// ---------------------------------------------------------------------------
// rmp::ecs over generated crowds and maps: among the boxes, the ones a game
// hands over by accident -- at NaN, at an infinity, at 1e30, sized negative.
//
// The grid's pairs are the plain loop's over every two boxes, layers and all,
// and its queries a scan of every box; move_box() never ends a box inside a
// solid cell it did not start buried in, never goes past where it was sent,
// and never turns a finite box into one that is not; a SpriteBatch holds what
// it was given, in order; and drawing any of it with no window does nothing.
//
// Each counterexample is a named case in tests/ecs_test.cpp.
// ---------------------------------------------------------------------------

#include "check.h"
#include "gen.h"

#include "../../src/rmp/tilemap/tilemap_internal.h"

#include <rmp/ecs.h>
#include <rmp/tilemap.h>

#include <doctest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

// covers: rmp::ecs::Grid::Grid()
// covers: rmp::ecs::Grid::~Grid()
// covers: rmp::ecs::Grid::Grid(Grid &&)
// covers: rmp::ecs::Grid::operator=(Grid &&)
// covers: rmp::ecs::Grid::build(std::span<const Rectangle>)
// covers: rmp::ecs::Grid::build(std::span<const Rectangle>, std::span<const unsigned int>, std::span<const unsigned int>)
// covers: rmp::ecs::Grid::pairs()
// covers: rmp::ecs::Grid::query(Rectangle, std::vector<std::uint32_t> &) const
// covers: rmp::ecs::Grid::query(Vector2, std::vector<std::uint32_t> &) const
// covers: rmp::ecs::move_box(const Tilemap &, Rectangle, Vector2)
// covers: rmp::ecs::SpriteBatch::SpriteBatch()
// covers: rmp::ecs::SpriteBatch::~SpriteBatch()
// covers: rmp::ecs::SpriteBatch::SpriteBatch(SpriteBatch &&)
// covers: rmp::ecs::SpriteBatch::operator=(SpriteBatch &&)
// covers: rmp::ecs::SpriteBatch::clear()
// covers: rmp::ecs::SpriteBatch::reserve(std::size_t)
// covers: rmp::ecs::SpriteBatch::add(const SpriteInstance &)
// covers: rmp::ecs::SpriteBatch::append(std::size_t)
// covers: rmp::ecs::SpriteBatch::sprites()
// covers: rmp::ecs::SpriteBatch::sprites() const
// covers: rmp::ecs::SpriteBatch::size() const
// covers: rmp::ecs::SpriteBatch::draw(const Texture2D &)
// covers: rmp::ecs::SpriteBatch::draw()
// covers: rmp::ecs::draw_sprites(const Texture2D &, std::span<const SpriteInstance>)
// covers: rmp::ecs::draw_rects(std::span<const SpriteInstance>)

namespace {

namespace gen = rmp::test::gen;

bool usable(const Rectangle &b) {
    return std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.width) &&
        std::isfinite(b.height) && std::isfinite(b.x + b.width) &&
        std::isfinite(b.y + b.height) && b.width >= 0 && b.height >= 0;
}

bool overlap(const Rectangle &a, const Rectangle &b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&
        b.y < a.y + a.height;
}

// A box of a crowd: mostly small and close, so that many touch; now and then
// one a game hands over by mistake.
rc::Gen<Rectangle> crowd_box() {
    return rc::gen::exec([] {
        if (*rc::gen::inRange(0, 12) == 0) return *gen::hostile_rect();
        const auto at = [] {
            return static_cast<float>(*rc::gen::inRange(-800, 800)) / 4.0f;
        };
        const auto size = [] {
            return static_cast<float>(*rc::gen::inRange(0, 160)) / 4.0f;
        };
        return Rectangle{ at(), at(), size(), size() };
    });
}

// A layer or a mask: one of four bits, none, or every bit.
rc::Gen<unsigned> bits() { return rc::gen::element(0U, 1U, 2U, 4U, 8U, 3U, 0xFFFFFFFFU); }

// Every two boxes, in order -- with layers and masks when `filtered`, a box
// past the end of either span taking 0.
std::vector<std::pair<std::uint32_t, std::uint32_t>>
loop_pairs(const std::vector<Rectangle> &boxes, bool filtered = false,
           const std::vector<unsigned> &layers = {},
           const std::vector<unsigned> &masks = {}) {
    const auto of = [](const std::vector<unsigned> &v, std::uint32_t i) {
        return i < v.size() ? v[i] : 0U;
    };
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    for (std::uint32_t a = 0; a < boxes.size(); ++a) {
        for (std::uint32_t b = a + 1; b < boxes.size(); ++b) {
            if (filtered && (of(masks, a) & of(layers, b)) == 0 &&
                (of(masks, b) & of(layers, a)) == 0)
                continue;
            if (usable(boxes[a]) && usable(boxes[b]) && overlap(boxes[a], boxes[b]))
                out.emplace_back(a, b);
        }
    }
    return out;
}

std::vector<std::pair<std::uint32_t, std::uint32_t>> grid_pairs(rmp::ecs::Grid &grid) {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> out;
    for (const rmp::ecs::Pair &p : grid.pairs()) out.emplace_back(p.a, p.b);
    return out;
}

// A map of `w` x `h` cells of `cell` pixels at `origin`, each solid or not.
struct MapSpec {
    int w = 1;
    int h = 1;
    int cell = 16;
    Vector2 origin{};
    std::vector<bool> solid;
};

rc::Gen<MapSpec> map_spec() {
    return rc::gen::exec([] {
        MapSpec m;
        m.w = *rc::gen::inRange(1, 14);
        m.h = *rc::gen::inRange(1, 10);
        m.cell = *rc::gen::element(8, 12, 16, 32);
        m.origin = Vector2{ static_cast<float>(*rc::gen::inRange(-64, 64)),
                            static_cast<float>(*rc::gen::inRange(-64, 64)) };
        const int density = *rc::gen::inRange(0, 4);
        for (int i = 0; i < m.w * m.h; ++i)
            m.solid.push_back(*rc::gen::inRange(0, 4) < density);
        return m;
    });
}

rmp::Tilemap map_of(const MapSpec &m) {
    auto data = std::make_unique<rmp::tilemap::detail::MapData>();
    data->origin = m.origin;
    data->tile_width = m.cell;
    data->tile_height = m.cell;
    rmp::tilemap::detail::Layer layer;
    layer.width = m.w;
    layer.height = m.h;
    layer.cell_width = m.cell;
    layer.cell_height = m.cell;
    layer.gids.assign(static_cast<std::size_t>(m.w) * static_cast<std::size_t>(m.h), 0);
    layer.solid_cells = m.solid;
    data->layers.push_back(std::move(layer));
    rmp::Tilemap map;
    rmp::tilemap::detail::Access::adopt(
        map,
        rmp::tilemap::detail::MapPtr(data.release(), &rmp::tilemap::detail::free_map));
    return map;
}

// A box near the map, or anywhere.
rc::Gen<Rectangle> box_near(const MapSpec &m) {
    return rc::gen::exec([m] {
        if (*rc::gen::inRange(0, 10) == 0) return *gen::hostile_rect();
        const auto span_x = static_cast<float>(m.w * m.cell);
        const auto span_y = static_cast<float>(m.h * m.cell);
        const auto quarter = [](float lo, float hi) {
            return lo +
                static_cast<float>(
                    *rc::gen::inRange(0, static_cast<int>((hi - lo) * 4) + 1)) /
                4.0f;
        };
        return Rectangle{ quarter(m.origin.x - 32, m.origin.x + span_x + 32),
                          quarter(m.origin.y - 32, m.origin.y + span_y + 32),
                          quarter(1, 40), quarter(1, 40) };
    });
}

rc::Gen<Vector2> move_delta() {
    return rc::gen::exec([] {
        if (*rc::gen::inRange(0, 8) == 0)
            return Vector2{ *gen::hostile_float(), *gen::hostile_float() };
        return Vector2{ static_cast<float>(*rc::gen::inRange(-2000, 2000)) / 8.0f,
                        static_cast<float>(*rc::gen::inRange(-2000, 2000)) / 8.0f };
    });
}

} // namespace

TEST_SUITE("property: ecs") {
    TEST_CASE("the grid is the O(n^2) loop") {
        rmp::test::check("the grid's pairs are the plain loop's, whatever the boxes", [] {
            const auto boxes = *rc::gen::container<std::vector<Rectangle>>(crowd_box());
            rmp::ecs::Grid grid;
            grid.build(boxes);
            RC_ASSERT(grid_pairs(grid) == loop_pairs(boxes));
            // Moved, it answers the same; built again, the same again.
            rmp::ecs::Grid moved(std::move(grid));
            RC_ASSERT(grid_pairs(moved) == loop_pairs(boxes));
            rmp::ecs::Grid assigned;
            assigned = std::move(moved);
            assigned.build(boxes);
            RC_ASSERT(grid_pairs(assigned) == loop_pairs(boxes));
        });
    }

    TEST_CASE("the grid is the loop with layers") {
        rmp::test::check(
            "with layers and masks, the grid's pairs are the plain loop's", [] {
                const auto boxes =
                    *rc::gen::container<std::vector<Rectangle>>(crowd_box());
                // Spans of their own lengths: shorter than the boxes gives the rest 0.
                const auto layers = *rc::gen::container<std::vector<unsigned>>(bits());
                const auto masks = *rc::gen::container<std::vector<unsigned>>(bits());
                rmp::ecs::Grid grid;
                grid.build(boxes, layers, masks);
                RC_ASSERT(grid_pairs(grid) == loop_pairs(boxes, true, layers, masks));
            });
    }

    TEST_CASE("a query is a scan") {
        rmp::test::check("a query finds what a scan of every box finds", [] {
            const auto boxes = *rc::gen::container<std::vector<Rectangle>>(crowd_box());
            const Rectangle area = *crowd_box();
            const Vector2 point{
                *rc::gen::oneOf(
                    gen::hostile_float(),
                    rc::gen::map(rc::gen::inRange(-900, 900),
                                 [](int v) { return static_cast<float>(v) / 4.0f; })),
                *rc::gen::oneOf(
                    gen::hostile_float(),
                    rc::gen::map(rc::gen::inRange(-900, 900),
                                 [](int v) { return static_cast<float>(v) / 4.0f; }))
            };
            rmp::ecs::Grid grid;
            grid.build(boxes);
            std::vector<std::uint32_t> found;
            grid.query(area, found);
            std::vector<std::uint32_t> scanned;
            if (usable(area)) {
                for (std::uint32_t i = 0; i < boxes.size(); ++i) {
                    if (usable(boxes[i]) && overlap(area, boxes[i])) scanned.push_back(i);
                }
            }
            RC_ASSERT(found == scanned);
            grid.query(point, found);
            scanned.clear();
            if (std::isfinite(point.x) && std::isfinite(point.y)) {
                for (std::uint32_t i = 0; i < boxes.size(); ++i) {
                    const Rectangle &b = boxes[i];
                    if (usable(b) && point.x >= b.x && point.x < b.x + b.width &&
                        point.y >= b.y && point.y < b.y + b.height)
                        scanned.push_back(i);
                }
            }
            RC_ASSERT(found == scanned);
        });
    }

    TEST_CASE("move_box against generated maps") {
        rmp::test::check("move_box never ends in a wall, nor past where it was sent", [] {
            const MapSpec spec = *map_spec();
            const rmp::Tilemap map = map_of(spec);
            const Rectangle box = *box_near(spec);
            const Vector2 delta = *move_delta();
            const rmp::ecs::Moved moved = rmp::ecs::move_box(map, box, delta);
            RC_LOG() << "map " << spec.w << "x" << spec.h << " cells of " << spec.cell
                     << " at " << spec.origin.x << "," << spec.origin.y << "; box "
                     << box.x << "," << box.y << " " << box.width << "x" << box.height
                     << "; delta " << delta.x << "," << delta.y << " -> " << moved.box.x
                     << "," << moved.box.y << '\n';
            // Its size never changes.
            const auto kept = [](float before, float after) {
                return std::isnan(before) ? std::isnan(after) : after == before;
            };
            RC_ASSERT(kept(box.width, moved.box.width));
            RC_ASSERT(kept(box.height, moved.box.height));
            const bool solid_box = box.width > 0 && box.height > 0 && usable(box);
            if (!solid_box) return;
            if (moved.buried) {
                RC_ASSERT(moved.box.x == box.x);
                RC_ASSERT(moved.box.y == box.y);
                RC_ASSERT(map.solid_in(moved.box));
                return;
            }
            RC_ASSERT(!map.solid_in(moved.box));
            RC_ASSERT(std::isfinite(moved.box.x));
            RC_ASSERT(std::isfinite(moved.box.y));
            // A box that started clear goes the way it was sent, no further, and
            // is stopped only on an axis it was sent along.
            if (map.solid_in(box)) return;
            // The steps add up in floats, as an object's do -- up to 4096 of
            // them -- so the end may be a little past or short of the sum.
            const auto within = [](float from, float to, float travel) {
                if (!std::isfinite(travel) || travel == 0 ||
                    !std::isfinite(from + travel))
                    return to == from;
                const float slack = 1e-3f * (1 + std::fabs(from) + std::fabs(travel));
                return travel > 0 ? (to >= from && to <= from + travel + slack)
                                  : (to <= from && to >= from + travel - slack);
            };
            RC_ASSERT(within(box.x, moved.box.x, delta.x));
            RC_ASSERT(within(box.y, moved.box.y, delta.y));
            const bool both_sides = moved.left && moved.right;
            const bool both_ends = moved.floor && moved.ceiling;
            RC_ASSERT(!both_sides);
            RC_ASSERT(!both_ends);
            if (moved.right) RC_ASSERT(delta.x > 0);
            if (moved.left) RC_ASSERT(delta.x < 0);
            if (moved.floor) RC_ASSERT(delta.y > 0);
            if (moved.ceiling) RC_ASSERT(delta.y < 0);
        });
    }

    TEST_CASE("a batch holds what it is given") {
        rmp::test::check("a sprite batch holds what it was given, in order", [] {
            const auto first =
                *rc::gen::container<std::vector<int>>(rc::gen::inRange(-1000, 1000));
            const std::size_t extra = *rc::gen::inRange<std::size_t>(0, 64);
            rmp::ecs::SpriteBatch batch;
            batch.reserve(*rc::gen::inRange<std::size_t>(0, 256));
            for (const int v : first)
                batch.add({ .position = { static_cast<float>(v), 0 } });
            const std::span<rmp::ecs::SpriteInstance> room = batch.append(extra);
            RC_ASSERT(room.size() == extra);
            for (std::size_t i = 0; i < extra; ++i)
                room[i].rotation = static_cast<float>(i);
            RC_ASSERT(batch.size() == first.size() + extra);
            const rmp::ecs::SpriteBatch &seen = batch;
            for (std::size_t i = 0; i < first.size(); ++i)
                RC_ASSERT(seen.sprites()[i].position.x == static_cast<float>(first[i]));
            for (std::size_t i = 0; i < extra; ++i)
                RC_ASSERT(batch.sprites()[first.size() + i].rotation ==
                          static_cast<float>(i));
            rmp::ecs::SpriteBatch moved(std::move(batch));
            RC_ASSERT(moved.size() == first.size() + extra);
            rmp::ecs::SpriteBatch assigned;
            assigned = std::move(moved);
            assigned.clear();
            RC_ASSERT(assigned.size() == 0);
        });
    }

    TEST_CASE("no window, no drawing") {
        rmp::test::check("drawing any sprites with no window does nothing", [] {
            const auto values =
                *rc::gen::container<std::vector<float>>(gen::hostile_float());
            rmp::ecs::SpriteBatch batch;
            for (std::size_t i = 0; i + 3 < values.size(); i += 4) {
                batch.add({ .position = { values[i], values[i + 1] },
                            .size = { values[i + 2], values[i + 3] },
                            .rotation = values[i] });
            }
            const std::size_t before = batch.size();
            const Texture2D texture{
                .id = 1, .width = 16, .height = 16, .mipmaps = 1, .format = 7
            };
            batch.draw(texture);
            batch.draw();
            rmp::ecs::draw_sprites(texture, batch.sprites());
            rmp::ecs::draw_rects(batch.sprites());
            RC_ASSERT(batch.size() == before);
        });
    }
}
