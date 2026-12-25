// The grid a path is looked for in, over a map that is any map.
#include "prove.h"
#include "rmp/behavior/behaviors_ai.cpp"

// What it asks of behaviors.cpp, as it is there: a function ESBMC does not see answers anything.
bool rmp::behavior::detail::finite(Vector2 v) {
    return std::isfinite(v.x) && std::isfinite(v.y);
}

// PROVES src/rmp/behavior/behaviors_ai.cpp: cell_of, inside
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors_ai.cpp: `if (fc < 0 || fr < 0 || fc >= static_cast<double>(columns) ||` -> `if (fc < 0 || fr < 0 || fc > static_cast<double>(columns) ||`
// BREAKS src/rmp/behavior/behaviors_ai.cpp: `if (!finite(p)) return false;` -> ``
// IKOS intervals
// IKOS BREAKS src/rmp/behavior/behaviors_ai.cpp: `if (!finite(p)) return false;\n        if (p.x < bounds.x` -> `int cells; if (cells > 0) return false;\n        if (p.x < bounds.x`
void prove_a_place_is_in_a_cell_of_the_grid_or_in_none() {
    rmp::Grid grid;
    grid.columns = any_of(1, 1 << 20);
    grid.rows = any_of(1, 1 << 20);
    grid.bounds = Rectangle{ any<float>(), any<float>(), any<float>(), any<float>() };
    grid.cell = Vector2{ any<float>(), any<float>() };
    grid.corner = Vector2{ any<float>(), any<float>() };
    RMP_GIVEN(std::isfinite(grid.bounds.x) && std::isfinite(grid.bounds.y) &&
              std::isfinite(grid.corner.x) && std::isfinite(grid.corner.y) &&
              grid.cell.x > 0 && grid.cell.y > 0);
    RMP_GIVEN(std::isfinite(grid.cell.x) && std::isfinite(grid.cell.y));
    int c = -1;
    int r = -1;
    if (grid.cell_of(Vector2{ any<float>(), any<float>() }, c, r))
        RMP_HOLDS(grid.inside(c, r), "a cell of the grid");
}

// The cells are in a list, a row after another.
// PROVES src/rmp/behavior/behaviors_ai.cpp: at
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors_ai.cpp: `return static_cast<std::size_t>(r) * static_cast<std::size_t>(columns) +` -> `return static_cast<std::size_t>(r) * static_cast<std::size_t>(rows) +`
// IKOS intervals
// IKOS BREAKS src/rmp/behavior/behaviors_ai.cpp: `return static_cast<std::size_t>(r) * static_cast<std::size_t>(columns) +` -> `return static_cast<std::size_t>(r) * static_cast<std::size_t>((this + 1)->columns) +`
void prove_a_cell_is_in_the_list() {
    rmp::Grid grid;
    grid.columns = any_of(1, 64);
    grid.rows = any_of(1, 64);
    const int c = any<int>();
    const int r = any<int>();
    RMP_GIVEN(grid.inside(c, r));
    RMP_HOLDS(grid.at(c, r) < static_cast<std::size_t>(grid.columns * grid.rows),
              "a place of the list");
}
