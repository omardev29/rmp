// ---------------------------------------------------------------------------
// The catalogue's third part, what moves on its own: Patrol, rmp::find_path()
// and Pathfind, Chase and StateMachine. The surface is include/rmp/behavior.h;
// the shared arithmetic is src/rmp/behavior/behaviors.cpp's, through
// behavior_internal.h.
//
// A path is looked for over the cells the solid ones are on -- which are not the
// map's own when an LDtk layer is shifted, or has cells of another size -- so it
// goes around exactly the cells a solid object collides with.
// ---------------------------------------------------------------------------

// PROVED BY IKOS, in the framework's tests/prove/ikos.txt: Grid::Grid, Grid::at, Grid::cell_of,
//     Grid::inside

#include <rmp/behavior.h>

#include <rmp/tilemap.h>

#include "../assets/animation_internal.h"
#include "behavior_internal.h"
#include "../internal.h"
#include "../scene/object_internal.h"
#include "../tilemap/tilemap_internal.h" // the solid cells' own grid, and what is between two places

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <queue>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Every hook below is one half of an interface: its signature is the
// contract's, and clang-tidy's advice to make one static or const would break
// it (src/rmp/behavior/behaviors.cpp says the same, at more length).
//
// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)
namespace rmp {

namespace {

using behavior::detail::finite;
using behavior::detail::length_of;
using behavior::detail::NEAR_ZERO;
using behavior::detail::normalised;
using behavior::detail::put;
using behavior::detail::say_nan;
using behavior::detail::seconds_of;

constexpr float DEGREES = 180.0f / std::numbers::pi_v<float>;

// The most cells a search walks. A map bigger than this -- 1024 by 1024 -- is
// not searched whole: find_path() says so once and finds nothing.
constexpr std::int64_t MOST_CELLS = std::int64_t{ 1 } << 20;

// Two goals this close are the same goal.
constexpr float SAME_PLACE = 0.5f;

// What walks somewhere is there: no float gets it much nearer. And what
// something stands in the way of is as good as there, this close.
constexpr float ON_IT = 0.01f;
constexpr float NEAR_ENOUGH = 2;

// How many places along one step a walker of the floor looks for its end.
constexpr float MOST_PROBES = 256;

Vector2 minus(Vector2 a, Vector2 b) { return Vector2{ a.x - b.x, a.y - b.y }; }

Vector2 times(Vector2 v, float k) { return Vector2{ v.x * k, v.y * k }; }

bool same_place(Vector2 a, Vector2 b) { return length_of(minus(a, b)) <= SAME_PLACE; }

bool sheet_has(const Object &self, std::string_view tag) {
    if (tag.empty() || !self.sprite.sheet.valid()) return false;
    return rmp::animation::detail::tag_index(self.sprite.sheet.raw(), tag) >= 0;
}

void play_if_there(Object &self, std::string_view tag) {
    if (sheet_has(self, tag) && self.sprite.playing() != tag) self.sprite.play(tag);
}

// The grid find_path() searches: the cells the solid ones are on, and which of
// them a walker keeping `clearance` from every solid cell cannot stand in.
struct Grid {
    Rectangle bounds{}; // the map's
    Vector2 cell{};
    Vector2 corner{}; // where the first cell begins: the map's corner, or before it
    int columns = 0;
    int rows = 0;
    std::vector<unsigned char> solid; // the map's own
    std::vector<unsigned char> blocked; // solid, or too near a solid one

    [[nodiscard]] bool inside(int c, int r) const {
        return c >= 0 && r >= 0 && c < columns && r < rows;
    }
    [[nodiscard]] std::size_t at(int c, int r) const {
        return static_cast<std::size_t>(r) * static_cast<std::size_t>(columns) +
            static_cast<std::size_t>(c);
    }

    // What the map's edge leaves of a cell along one axis: all of it, but for the
    // first and the last when the map does not begin or end on a line.
    struct Stretch {
        float from = 0;
        float size = 0;
        bool whole = true;
    };
    static Stretch stretch(float corner, float size, int i, float low, float high) {
        const float from = corner + static_cast<float>(i) * size;
        const float to = corner + static_cast<float>(i + 1) * size;
        if (from >= low && to <= high) return Stretch{ .from = from, .size = size };
        const float left = std::max(from, low);
        return Stretch{ .from = left,
                        .size = std::max(std::min(to, high) - left, 0.0f),
                        .whole = false };
    }
    [[nodiscard]] Stretch column(int c) const {
        return stretch(corner.x, cell.x, c, bounds.x, bounds.x + bounds.width);
    }
    [[nodiscard]] Stretch row(int r) const {
        return stretch(corner.y, cell.y, r, bounds.y, bounds.y + bounds.height);
    }
    [[nodiscard]] Vector2 centre(int c, int r) const {
        const Stretch across = column(c);
        const Stretch down = row(r);
        return Vector2{ across.whole ? corner.x + (static_cast<float>(c) + 0.5f) * cell.x
                                     : across.from + across.size / 2,
                        down.whole ? corner.y + (static_cast<float>(r) + 0.5f) * cell.y
                                   : down.from + down.size / 2 };
    }
    // From the middle of one cell to the middle of another, along one axis.
    static float between(const Stretch &a, const Stretch &b, int cells, float size) {
        if (cells == 0) return 0;
        return static_cast<float>(cells - 1) * size + (a.size + b.size) / 2;
    }
    // Whether the map's edge cuts any of them.
    [[nodiscard]] bool cut() const {
        return !column(0).whole || !column(columns - 1).whole || !row(0).whole ||
            !row(rows - 1).whole;
    }
    // The cell a point is in, or false outside the map.
    bool cell_of(Vector2 p, int &c, int &r) const {
        if (!finite(p)) return false;
        if (p.x < bounds.x || p.y < bounds.y || p.x >= bounds.x + bounds.width ||
            p.y >= bounds.y + bounds.height) {
            return false;
        }
        // In double, as the map works out which cell a point is in.
        const double fc = std::floor((static_cast<double>(p.x) - corner.x) / cell.x);
        const double fr = std::floor((static_cast<double>(p.y) - corner.y) / cell.y);
        if (fc < 0 || fr < 0 || fc >= static_cast<double>(columns) ||
            fr >= static_cast<double>(rows)) {
            return false;
        }
        c = static_cast<int>(fc);
        r = static_cast<int>(fr);
        return true;
    }
};

// A cell is blocked when a solid cell comes nearer its centre than the
// clearance: a walker that wide, centred there, would touch it.
void keep_clear(Grid &grid, float clearance) {
    if (!(clearance > 0) || !std::isfinite(clearance)) return;
    // Never further than the grid: a clearance wider than the map blocks it
    // all, and a reach past int's range was undefined.
    const int reach_x = static_cast<int>(
        std::min(std::ceil(clearance / grid.cell.x), static_cast<float>(grid.columns)));
    const int reach_y = static_cast<int>(
        std::min(std::ceil(clearance / grid.cell.y), static_cast<float>(grid.rows)));
    for (int r = 0; r < grid.rows; ++r) {
        for (int c = 0; c < grid.columns; ++c) {
            if (grid.solid[grid.at(c, r)] != 0) continue;
            const Vector2 middle = grid.centre(c, r);
            bool near = false;
            for (int dr = -reach_y; dr <= reach_y && !near; ++dr) {
                for (int dc = -reach_x; dc <= reach_x && !near; ++dc) {
                    const int nc = c + dc;
                    const int nr = r + dr;
                    if (!grid.inside(nc, nr) || grid.solid[grid.at(nc, nr)] == 0)
                        continue;
                    const float left =
                        grid.corner.x + static_cast<float>(nc) * grid.cell.x;
                    const float top =
                        grid.corner.y + static_cast<float>(nr) * grid.cell.y;
                    const float dx = std::max(
                        { left - middle.x, 0.0f, middle.x - (left + grid.cell.x) });
                    const float dy = std::max(
                        { top - middle.y, 0.0f, middle.y - (top + grid.cell.y) });
                    near = dx * dx + dy * dy < clearance * clearance;
                }
            }
            if (near) grid.blocked[grid.at(c, r)] = 1;
        }
    }
}

bool build_grid(const Tilemap &map, const tilemap::detail::SolidGrid &solids,
                float clearance, Grid &grid) {
    grid.bounds = map.bounds();
    grid.cell = solids.cell;
    grid.corner = solids.corner;
    if (!(grid.cell.x > 0) || !(grid.cell.y > 0)) return false;
    // Rounded UP: LDtk's level may end in the middle of a cell, and what there is
    // of that one is a place to walk like any other.
    const double columns = std::ceil(
        (static_cast<double>(grid.bounds.x) + grid.bounds.width - grid.corner.x) /
        grid.cell.x);
    const double rows = std::ceil(
        (static_cast<double>(grid.bounds.y) + grid.bounds.height - grid.corner.y) /
        grid.cell.y);
    if (!(grid.bounds.width > 0) || !(grid.bounds.height > 0) || !(columns >= 1) ||
        !(rows >= 1)) {
        return false;
    }
    if (columns * rows > static_cast<double>(MOST_CELLS)) {
        RMP_REPORT_ONCE(
            "PATH: the map has %.0f cells, and a path is searched over %lld at "
            "most. Nothing was found.",
            columns * rows, static_cast<long long>(MOST_CELLS));
        return false;
    }
    grid.columns = static_cast<int>(columns);
    grid.rows = static_cast<int>(rows);
    const std::size_t cells =
        static_cast<std::size_t>(grid.columns) * static_cast<std::size_t>(grid.rows);
    grid.solid.assign(cells, 0);
    for (int r = 0; r < grid.rows; ++r) {
        for (int c = 0; c < grid.columns; ++c) {
            grid.solid[grid.at(c, r)] = map.solid_at(grid.centre(c, r)) ? 1 : 0;
        }
    }
    grid.blocked = grid.solid;
    if (solids.whole) {
        keep_clear(grid, clearance);
        return true;
    }
    // Solid cells that stand across this grid's lines are measured one by one.
    if (!(clearance > 0) || !std::isfinite(clearance)) return true;
    const tilemap::detail::MapData &data = *tilemap::detail::Access::data(map);
    for (int r = 0; r < grid.rows; ++r) {
        for (int c = 0; c < grid.columns; ++c) {
            const Vector2 middle = grid.centre(c, r);
            if (tilemap::detail::solid_near(data, middle, middle, clearance))
                grid.blocked[grid.at(c, r)] = 1;
        }
    }
    return true;
}

// Whether nothing solid on the map stands between `a` and `b`. What only grazes the
// line does not: its corner, or a face the line runs along.
bool clear_line(const Tilemap &map, Vector2 a, Vector2 b) {
    return !map.valid() ||
        !tilemap::detail::crosses_solid(*tilemap::detail::Access::data(map), a, b);
}

// Two places in one cell with something solid between them that is smaller than a
// cell: by the middle of the cell, or of one beside it, whichever is shortest.
std::vector<Vector2> around_in_cell(const Tilemap &map, const Grid &grid, Vector2 from,
                                    Vector2 to, int c, int r) {
    std::vector<Vector2> path;
    float best = std::numeric_limits<float>::infinity();
    for (int dr = -1; dr <= 1; ++dr) {
        for (int dc = -1; dc <= 1; ++dc) {
            if (!grid.inside(c + dc, r + dr) ||
                grid.blocked[grid.at(c + dc, r + dr)] != 0) {
                continue;
            }
            const Vector2 by = grid.centre(c + dc, r + dr);
            const float way = length_of(minus(by, from)) + length_of(minus(to, by));
            if (way >= best || !clear_line(map, from, by) || !clear_line(map, by, to))
                continue;
            best = way;
            path = { by, to };
        }
    }
    return path;
}

} // namespace

std::vector<Vector2> find_path(const Tilemap &map, Vector2 from, Vector2 to,
                               const PathOptions &options) {
    if (!map.valid()) return {};
    const tilemap::detail::MapData &data = *tilemap::detail::Access::data(map);
    const tilemap::detail::SolidGrid solids = tilemap::detail::solid_grid(data);
    Grid grid;
    if (!build_grid(map, solids, options.clearance, grid)) return {};
    int sc = 0;
    int sr = 0;
    int gc = 0;
    int gr = 0;
    if (!grid.cell_of(from, sc, sr) || !grid.cell_of(to, gc, gr)) return {};
    // The two places themselves, and not the middles of their cells.
    if (map.solid_at(from) || map.solid_at(to)) return {};
    // Standing near a wall is where a walker starts and ends; only the cells
    // between them have to keep the clearance.
    grid.blocked[grid.at(sc, sr)] = 0;
    grid.blocked[grid.at(gc, gr)] = 0;
    if (sc == gc && sr == gr) {
        if (solids.whole || clear_line(map, from, to)) return { to };
        return around_in_cell(map, grid, from, to, sc, sr);
    }

    const std::size_t cells = grid.blocked.size();
    const float infinity = std::numeric_limits<float>::infinity();
    std::vector<float> cost(cells, infinity);
    std::vector<int> came(cells, -1);
    std::vector<unsigned char> done(cells, 0);
    // Between two middles: a cell a step, and less into one the map's edge cuts.
    const float wide = grid.cell.x;
    const float tall = grid.cell.y;
    const bool cut = grid.cut();
    const auto across = [&grid, wide, cut](int a, int b) {
        const int steps = std::abs(a - b);
        return cut ? Grid::between(grid.column(a), grid.column(b), steps, wide)
                   : static_cast<float>(steps) * wide;
    };
    const auto down = [&grid, tall, cut](int a, int b) {
        const int steps = std::abs(a - b);
        return cut ? Grid::between(grid.row(a), grid.row(b), steps, tall)
                   : static_cast<float>(steps) * tall;
    };
    const auto slant = [](float dx, float dy) { return std::sqrt(dx * dx + dy * dy); };
    const auto guess = [&](int c, int r) {
        const float dx = across(c, gc);
        const float dy = down(r, gr);
        if (!options.diagonal) return dx + dy;
        // With a cell that is cut, eight directions can cost less than the steps
        // of a whole one say, and a guess may never be over: the straight line.
        if (cut) return slant(dx, dy);
        // Octile: the diagonal steps first, then the straight ones.
        const float both = std::min(dx / wide, dy / tall);
        return dx + dy + both * (slant(wide, tall) - wide - tall);
    };

    using Entry = std::pair<float, int>; // (estimate, cell)
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> open;
    const std::size_t start = grid.at(sc, sr);
    const std::size_t goal = grid.at(gc, gr);
    // Where a walker is in a cell: its middle, but for the two ends.
    const auto place = [&](std::size_t cell, int c, int r) {
        return cell == start ? from : (cell == goal ? to : grid.centre(c, r));
    };
    cost[start] = 0;
    open.emplace(guess(sc, sr), static_cast<int>(start));
    while (!open.empty()) {
        const auto [estimate, here_int] = open.top();
        (void)estimate;
        open.pop();
        const auto here = static_cast<std::size_t>(here_int);
        if (done[here] != 0) continue;
        done[here] = 1;
        if (here == goal) break;
        const int c = here_int % grid.columns;
        const int r = here_int / grid.columns;
        for (int dr = -1; dr <= 1; ++dr) {
            for (int dc = -1; dc <= 1; ++dc) {
                if (dc == 0 && dr == 0) continue;
                const bool diagonal = dc != 0 && dr != 0;
                if (diagonal && !options.diagonal) continue;
                const int nc = c + dc;
                const int nr = r + dr;
                if (!grid.inside(nc, nr) || grid.blocked[grid.at(nc, nr)] != 0) continue;
                // A diagonal step never cuts a corner: both cells beside it
                // must be open too.
                if (diagonal &&
                    (grid.blocked[grid.at(c + dc, r)] != 0 ||
                     grid.blocked[grid.at(c, r + dr)] != 0)) {
                    continue;
                }
                const std::size_t next = grid.at(nc, nr);
                const float step = diagonal ? slant(across(c, nc), down(r, nr))
                                            : across(c, nc) + down(r, nr);
                const float through = cost[here] + step;
                if (!(through < cost[next])) continue;
                // Two open middles say nothing of a wall that stands across the
                // lines, between them.
                if (!solids.whole &&
                    tilemap::detail::solid_near(
                        data, place(here, c, r), place(next, nc, nr),
                        here == start || next == goal ? 0.0f : options.clearance)) {
                    continue;
                }
                cost[next] = through;
                came[next] = here_int;
                open.emplace(through + guess(nc, nr), static_cast<int>(next));
            }
        }
    }
    if (done[goal] == 0) return {};

    std::vector<Vector2> path;
    const auto columns = static_cast<std::size_t>(grid.columns);
    for (std::size_t at = goal; at != start; at = static_cast<std::size_t>(came[at])) {
        path.push_back(
            grid.centre(static_cast<int>(at % columns), static_cast<int>(at / columns)));
    }
    std::ranges::reverse(path);
    path.back() = to;
    return path;
}

namespace behavior {

// ---------------------------------------------------------------------------
// Patrol
// ---------------------------------------------------------------------------

Patrol Patrol::from(const MapObject &object) {
    Patrol made;
    const int points = object.property_count("path");
    if (points > 0) {
        made.waypoints.push_back(object.position);
        for (int i = 0; i < points; ++i) {
            made.waypoints.push_back(object.property_point("path", i, object.position));
        }
    }
    made.speed = object.property_float("speed", made.speed);
    made.wait = object.property_float("wait", made.wait);
    made.ping_pong = object.property_bool("ping_pong", made.ping_pong);
    return made;
}

namespace {

// As far along its waypoints as it gets in `seconds`, its waits included: onto each
// one it reaches, and what is left of the frame is the way to the next. It used to
// stand on any that was a unit away, which on a path of close ones was a unit a
// frame whatever its speed; and to stay there until the next frame, which made a
// path of many slower than its speed. True while it is on its way.
bool walk_waypoints(Patrol &patrol, Object &self, const float seconds) {
    auto &ours = patrol.ours;
    self.velocity = Vector2{};
    float time = seconds;
    // Whether the wait it has left is over with some of the frame to spare.
    const auto waited = [&] {
        const float left = std::max(ours.waited, 0.0f);
        ours.waited = left > time ? left - time : 0.0f;
        time = left > time ? 0.0f : time - left;
        return !(ours.waited > 0);
    };
    if (!waited()) return false;
    const int count = static_cast<int>(patrol.waypoints.size());
    // Once round at most: on a path shorter than a frame's way there is no end.
    for (int reached = 0; reached <= count; ++reached) {
        const Vector2 goal = patrol.waypoints[static_cast<std::size_t>(ours.index)];
        const Vector2 to = minus(goal, self.position);
        const float left = length_of(to);
        // A sum of steps ends a few units in the last place short of what it is
        // the sum of.
        if (!(left <= std::max(patrol.speed * time, 0.0f) + ON_IT * 0.1f)) {
            const float share = seconds > 0 ? time / seconds : 1.0f;
            put(self.velocity, times(normalised(to), patrol.speed * share), "Patrol");
            return true;
        }
        put(self.position, goal, "Patrol");
        if (patrol.speed > 0) time = std::max(time - left / patrol.speed, 0.0f);
        if (count == 1) return false;
        if (patrol.ping_pong) {
            if (ours.index + ours.step < 0 || ours.index + ours.step >= count) {
                ours.step = -ours.step;
            }
            ours.index += ours.step;
        } else {
            ours.index = (ours.index + 1) % count;
        }
        ours.waited = patrol.wait > 0 ? patrol.wait : 0;
        if (!waited()) return false;
    }
    return true;
}

// How far it may go along the floor before the ground in front of it ends: all of
// `travel`, or to the first place with nothing under it when a step that long
// would take it past. One probe a unit past its front was enough only for steps
// shorter than itself, and a longer one put all of it over the edge between two
// looks.
float before_a_drop(const Tilemap &map, const Rectangle &box, const float way,
                    const float travel) {
    const float front = way > 0 ? box.x + box.width + 1 : box.x - 1;
    const float under = box.y + box.height + 2;
    const auto floor_at = [&](const float further) {
        return map.solid_at(Vector2{ front + way * further, under });
    };
    // A step that ends with some of it on the ground and its front past the edge is
    // what the next look is for, and always was.
    if (!floor_at(travel) &&
        map.solid_in(Rectangle{ box.x + way * travel, box.y + box.height, box.width, 2 }))
        return travel;
    // A cell is a unit wide at the least.
    const float step = std::max(1.0f, travel / MOST_PROBES);
    for (float further = 0;; further += step) {
        const float here = std::min(further, travel);
        if (!floor_at(here)) return std::clamp(further - step + 1, 0.0f, travel);
        if (here >= travel) return travel;
    }
}

} // namespace

void Patrol::_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    say_nan("Patrol", { { "speed", speed }, { "wait", wait } });
    bool moving = false;
    if (!waypoints.empty()) {
        const int count = static_cast<int>(waypoints.size());
        ours.index = std::clamp(ours.index, 0, count - 1);
        moving = walk_waypoints(*this, self, seconds);
    } else {
        // Along the floor: turn at a wall, before a drop, or when something
        // stopped it -- a solid object the map does not know.
        if (!ours.started) ours.way = self.flip_x ? -1.0f : 1.0f;
        bool turn = ours.walked && seconds > 0 &&
            std::fabs(self.position.x - ours.was_x) < NEAR_ZERO;
        const Ref<Scene> scene = Storage::spawned_in(self);
        const Rectangle box = self.world_collider();
        if (!turn && scene && scene->map.valid() && box.width > 0 && box.height > 2) {
            const Tilemap &map = scene->map;
            const float front = ours.way > 0 ? box.x + box.width + 1 : box.x - 1;
            const bool wall = map.solid_in(Rectangle{ ours.way > 0 ? front - 1 : front,
                                                      box.y + 1, 1, box.height - 2 });
            const bool grounded =
                map.solid_in(Rectangle{ box.x, box.y + box.height, box.width, 2 });
            const bool ledge = turn_at_ledges && grounded &&
                !map.solid_at(Vector2{ front, box.y + box.height + 2 });
            turn = wall || ledge;
        }
        if (turn) ours.way = -ours.way;
        float pace = speed;
        const float travel = speed * seconds;
        if (turn_at_ledges && travel > 1 && std::isfinite(travel) && scene &&
            scene->map.valid() && box.width > 0 && box.height > 2 &&
            scene->map.solid_in(Rectangle{ box.x, box.y + box.height, box.width, 2 })) {
            const float free = before_a_drop(scene->map, box, ours.way, travel);
            if (free < travel) pace = free / seconds;
        }
        // In a frame of no time nobody walks, and what the last one asked for is
        // still what the next one looks at.
        if (seconds > 0) {
            ours.was_x = self.position.x;
            ours.walked = speed != 0;
        }
        put(self.velocity.x, ours.way * pace, "Patrol");
        moving = speed != 0;
    }
    ours.started = true;
    if (self.velocity.x < -NEAR_ZERO) self.flip_x = true;
    if (self.velocity.x > NEAR_ZERO) self.flip_x = false;
    if (!self.has<Animator>()) play_if_there(self, moving ? walk : idle);
}

// ---------------------------------------------------------------------------
// Pathfind
// ---------------------------------------------------------------------------

void Pathfind::_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    // Whoever steers it says at each of its own updates how near to come; the one
    // who no longer does leaves it with the whole way to go.
    const float stop = std::exchange(ours.stop, 0.0f);
    if (stop != ours.kept) {
        ours.kept = stop;
        ours.arrived = false;
    }
    say_nan("Pathfind",
            { { "speed", speed },
              { "clearance", clearance },
              { "repath_every", repath_every } });
    std::optional<Vector2> where = goal;
    if (const Ref<Object> t = target.get()) where = t->position;
    if (!where || !finite(*where)) {
        // Nowhere to go: it leaves the velocity to whoever else moves it. And
        // it aimed for nowhere, which no goal is the same place as: `aimed`
        // started at (0, 0), so a first goal at the origin given after this
        // read as reached, and the agent never set out (issue #91).
        ours.path.clear();
        ours.next = 0;
        ours.arrived = true;
        ours.aimed = Vector2{ std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::quiet_NaN() };
        return;
    }
    ours.since += seconds;
    // It is there, or there is no way there from here, and it stays -- until
    // something moves it, which is a new place to look for a way from. No more
    // often than it looks while it walks: a crowd at one goal pushes itself about.
    const bool freed = ours.held_off && ours.since >= repath_every &&
        !objects::detail::kept_from(self, *where);
    const bool settled =
        ours.arrived && !freed && !ours.pressing && same_place(*where, ours.aimed);
    const bool moved = length_of(minus(self.position, ours.rested)) > NEAR_ENOUGH &&
        ours.since >= repath_every;
    if (settled && !moved) {
        self.velocity = Vector2{};
        return;
    }
    const bool spent = static_cast<std::size_t>(ours.next) >= ours.path.size();
    // A fixed goal can acquire a new wall. Recheck the next leg cheaply
    // before paying for another search on an unchanged map.
    const auto blocked = [&] {
        const Ref<Scene> scene = Storage::spawned_in(self);
        return scene && scene->map.valid() &&
            tilemap::detail::solid_near(*tilemap::detail::Access::data(scene->map),
                                        self.position, path().front(), clearance);
    };
    const bool due = ours.since >= repath_every;
    const bool search = spent || (due && (!same_place(*where, ours.aimed) || blocked()));
    if (due) ours.since = 0;
    if (search) {
        const Ref<Scene> scene = Storage::spawned_in(self);
        if (scene && scene->map.valid()) {
            ours.path =
                find_path(scene->map, self.position, *where,
                          PathOptions{ .diagonal = diagonal, .clearance = clearance });
        } else {
            ours.path = { *where };
        }
        ours.next = 0;
        ours.since = 0;
        ours.aimed = *where;
        ours.left = std::numeric_limits<float>::infinity();
        ours.arrived = ours.path.empty();
        ours.held_off = false;
        ours.pressing = false;
        if (ours.arrived) {
            ours.rested = self.position;
            self.velocity = Vector2{};
            return;
        }
    }
    // Being able to reach a turn this tick does not put us around it.
    const auto ahead = [&] {
        RMP_INVARIANT(ours.next >= 0 &&
                          static_cast<std::size_t>(ours.next) < ours.path.size(),
                      "who walks a path walks to a point of it");
        return minus(ours.path[static_cast<std::size_t>(ours.next)], self.position);
    };
    const int last = static_cast<int>(ours.path.size()) - 1;
    // Eight-way movement can steer toward the following waypoint as
    // soon as it is in reach, provided the shortcut keeps its clearance.
    const float reach = diagonal ? std::max(NEAR_ENOUGH, speed * seconds) : ON_IT;
    while (ours.next < last && length_of(ahead()) <= reach) {
        if (diagonal) {
            const Ref<Scene> scene = Storage::spawned_in(self);
            if (scene && scene->map.valid() &&
                tilemap::detail::solid_near(*tilemap::detail::Access::data(scene->map),
                                            self.position, path()[1], clearance))
                break;
        }
        ++ours.next;
    }
    const Vector2 to = ahead();
    const float left =
        ours.next == last ? std::max(length_of(to) - stop, 0.0f) : length_of(to);
    const float pace = seconds > 0 ? std::min(speed, left / seconds) : speed;
    if (ours.next == last) {
        // On it, or as near as whatever stands there lets it: it got no nearer.
        const bool stopped = left <= NEAR_ENOUGH && left >= ours.left;
        // Of something bigger than that, only when it is what is on the goal: one
        // in the way of it may move, and is no arrival.
        const bool stalled =
            seconds > 0 && left > ours.left - std::min(ON_IT, speed * seconds / 100);
        // Whom it goes after is the exception: it is there, and goes on against them.
        // Held still it would touch them no more, and a Hitbox of its would hit nobody.
        ours.pressing =
            stalled && target && objects::detail::keeps_off(*target, self, *where);
        const bool held_off =
            stalled && !ours.pressing && objects::detail::kept_from(self, *where);
        if (left <= ON_IT || (stopped && !ours.pressing) || held_off) {
            ++ours.next;
            ours.arrived = true;
            ours.held_off = held_off;
            ours.rested = self.position;
            self.velocity = Vector2{};
            return;
        }
        ours.left = seconds > 0 ? left : std::numeric_limits<float>::infinity();
    }
    if (ours.next != last) ours.pressing = false;
    ours.arrived = ours.pressing;
    put(self.velocity, times(normalised(to), pace), "Pathfind");
}

// ---------------------------------------------------------------------------
// Chase
// ---------------------------------------------------------------------------

namespace {

bool can_see(const Chase &chase, const Object &self, const Object &target,
             Vector2 facing) {
    const Vector2 to = minus(target.position, self.position);
    const float d = length_of(to);
    if (!std::isfinite(d)) return false;
    if (chase.sight > 0 && d > chase.sight) return false;
    if (chase.fov < 360 && d > NEAR_ZERO) {
        const float half = std::max(chase.fov, 0.0f) / 2 / DEGREES;
        const float along = (facing.x * to.x + facing.y * to.y) / d;
        if (along < std::cos(half)) return false;
    }
    if (chase.line_of_sight) {
        const Ref<Scene> scene = Storage::spawned_in(self);
        if (scene && !clear_line(scene->map, self.position, target.position))
            return false;
    }
    return true;
}

// Where a chaser is going, and how: no nearer to it than `stop`.
struct Heading {
    Vector2 where{};
    Handle<Object> follow; // who is there, when it is seen
    float speed = 0;
    float stop = 0;
};

// Steers the Pathfind on `self`, if it has one, or the velocity straight.
void head_for(Object &self, const Heading &to, float seconds) {
    if (const Ref<Pathfind> path = self.get<Pathfind>()) {
        path->speed = to.speed;
        path->target = to.follow;
        path->goal = to.where;
        path->ours.stop = std::isfinite(to.stop) ? std::max(to.stop, 0.0f) : 0.0f;
        return;
    }
    const Vector2 way = minus(to.where, self.position);
    const float stop = std::max(to.stop, 0.0f);
    const float distance = length_of(way);
    if (distance <= std::max(stop + ON_IT, 1.0f)) {
        self.velocity = Vector2{};
        return;
    }
    // As Follow: it asks for no more than takes it there this frame. At full
    // speed the last step went past, and the next one back past it again, for
    // good, with every frame longer than the way across.
    const float pace =
        seconds > 0 ? std::min(to.speed, (distance - stop) / seconds) : to.speed;
    put(self.velocity, times(normalised(way), pace), "Chase");
}

void stand(Object &self) {
    if (const Ref<Pathfind> path = self.get<Pathfind>()) {
        path->target = Handle<Object>{};
        path->goal.reset();
    }
    self.velocity = Vector2{};
}

} // namespace

Chase Chase::from(const MapObject &object) {
    Chase made;
    made.speed = object.property_float("speed", made.speed);
    made.sight = object.property_float("sight", made.sight);
    made.fov = object.property_float("fov", made.fov);
    return made;
}

// cppcheck-suppress constParameterReference ; a hook's signature is the API's
void Chase::_ready(Object &self) {
    ours.home = self.position;
    ours.facing = Vector2{ self.flip_x ? -1.0f : 1.0f, 0 };
}

void Chase::_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    say_nan("Chase",
            { { "speed", speed },
              { "sight", sight },
              { "fov", fov },
              { "lose_after", lose_after },
              { "stop_distance", stop_distance } });
    const Vector2 moving = normalised(self.velocity);
    if (moving.x != 0 || moving.y != 0) {
        ours.facing = moving;
    } else if (std::fabs(ours.facing.y) < NEAR_ZERO) {
        ours.facing = Vector2{ self.flip_x ? -1.0f : 1.0f, 0 };
    }

    const Ref<Object> seen = target.get();
    ours.sees = seen && seen->alive() && can_see(*this, self, *seen, ours.facing);
    if (ours.sees) {
        ours.last_seen = seen->position;
        ours.unseen = 0;
        if (!ours.chasing) {
            ours.chasing = true;
            ours.going_home = false;
            self.enable<Patrol>(false);
            on_spot(self, *seen);
            if (!self.alive()) return;
        }
    } else if (ours.chasing) {
        ours.unseen += seconds;
        if (ours.unseen >= lose_after) {
            ours.chasing = false;
            on_lose(self);
            if (!self.alive()) return;
            if (return_home) {
                ours.going_home = true;
            } else {
                stand(self);
                self.enable<Patrol>(true);
            }
        }
    }

    if (ours.chasing) {
        const Vector2 where = ours.sees ? seen->position : ours.last_seen;
        const float d = length_of(minus(where, self.position));
        if (d <= stop_distance || (!ours.sees && d <= NEAR_ENOUGH)) {
            stand(self);
            return;
        }
        head_for(self,
                 Heading{ .where = where,
                          .follow = ours.sees ? target : Handle<Object>{},
                          .speed = speed,
                          .stop = ours.sees ? stop_distance : 0 },
                 seconds);
        return;
    }
    if (ours.going_home) {
        if (length_of(minus(ours.home, self.position)) <= NEAR_ENOUGH) {
            stand(self);
            ours.going_home = false;
            self.enable<Patrol>(true);
            return;
        }
        head_for(self, Heading{ .where = ours.home, .speed = speed }, seconds);
    }
}

// ---------------------------------------------------------------------------
// StateMachine
// ---------------------------------------------------------------------------

namespace {

int state_index(const StateMachine &machine, std::string_view name) {
    for (std::size_t i = 0; i < machine.states.size(); ++i) {
        if (machine.states[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

void say_no_state(std::string_view name) {
    RMP_REPORT_ONCE_KEYED(name,
                          "BEHAVIOR: a StateMachine has no state called '%.*s'; it stays "
                          "in the one it is in.",
                          static_cast<int>(name.size()), name.data());
}

// Whether this machine is the one `self` has.
bool is_on(const Object &self, StateMachine &machine) {
    return self.get<StateMachine>() == Ref<StateMachine>(machine);
}

// Whether there is still a machine to go on with after one of the game's calls:
// it may have destroyed the object, or taken the machine off it.
class Going {
public:
    Going(const Object &self, StateMachine &machine) : _attached(is_on(self, machine)) {}
    [[nodiscard]] bool on(const Object &self, StateMachine &machine) const {
        return self.alive() && (!_attached || is_on(self, machine));
    }

private:
    bool _attached; // or it is run by hand, and there is only the object to ask
};

// Out of the state it is in and into another. False when that was the end of it.
bool enter(StateMachine &machine, Object &self, int index, const Going &going) {
    auto at = static_cast<std::size_t>(index);
    if (machine.ours.current >= 0 &&
        static_cast<std::size_t>(machine.ours.current) < machine.states.size()) {
        const std::string destination = machine.states[at].name;
        machine.states[static_cast<std::size_t>(machine.ours.current)].on_exit(self);
        // What the next one does as it begins -- a sound, a spawn -- is not done
        // for an object that is gone.
        if (!going.on(self, machine)) return false;
        index = state_index(machine, destination);
        if (index < 0) {
            machine.ours.current = -1;
            return false;
        }
        at = static_cast<std::size_t>(index);
    }
    machine.ours.current = index;
    machine.ours.seconds = 0;
    // Every behavior some state names runs in the states that name it, and
    // only there.
    const std::vector<int> &on = machine.states[at].enables;
    for (const State &state : machine.states) {
        for (const int kind : state.enables) {
            (void)rmp::detail::set_enabled(self, kind,
                                           std::ranges::find(on, kind) != on.end());
        }
    }
    machine.states[at].on_enter(self);
    return going.on(self, machine);
}

} // namespace

std::string_view StateMachine::state() const {
    if (ours.current < 0 || static_cast<std::size_t>(ours.current) >= states.size())
        return {};
    return states[static_cast<std::size_t>(ours.current)].name;
}

void StateMachine::_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    if (states.empty()) return;
    const Going going(self, *this);
    // What go() was asked for up to now. What a call below asks for is the next
    // update's, whichever call it is: the first state's on_enter had its own
    // taken back out from under it before it had been the state of any frame.
    const std::string wanted = std::exchange(ours.pending, std::string());
    if (ours.current < 0 || static_cast<std::size_t>(ours.current) >= states.size()) {
        int first = initial.empty() ? 0 : state_index(*this, initial);
        if (first < 0) {
            say_no_state(initial);
            first = 0;
        }
        if (!enter(*this, self, first, going)) return;
    }
    if (!wanted.empty()) {
        const int index = state_index(*this, wanted);
        if (index < 0) {
            say_no_state(wanted);
        } else if (!enter(*this, self, index, going)) {
            return;
        }
    }
    // The test can reorder this very list. Follow the destination it
    // was testing, even when another transition takes its index.
    for (std::size_t i = 0; i < transitions.size(); ++i) {
        if (!transitions[i].from.empty() && transitions[i].from != state()) continue;
        if (transitions[i].to == state()) continue;
        const auto key = RuleIdentity::of(transitions[i].when);
        const bool moves = transitions[i].when(self);
        if (!going.on(self, *this)) return;
        if (!moves) continue;
        const auto selected =
            std::ranges::find_if(transitions, [&](const Transition &rule) {
                return RuleIdentity::of(rule.when) == key;
            });
        if (selected == transitions.end()) continue;
        const std::string_view destination = selected->to;
        const int index = state_index(*this, destination);
        if (index < 0) {
            say_no_state(destination);
            continue;
        }
        if (!enter(*this, self, index, going)) return;
        break;
    }
    ours.seconds += seconds;
    if (static_cast<std::size_t>(ours.current) < states.size())
        states[static_cast<std::size_t>(ours.current)].on_update(self, seconds);
}

} // namespace behavior

} // namespace rmp
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)
