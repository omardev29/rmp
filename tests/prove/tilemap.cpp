// The cells of a map, and which of them a place in the world is in.
#include "prove.h"
#include "rmp/tilemap/tilemap.cpp"

namespace {
rmp::tilemap::detail::Layer any_layer() {
    rmp::tilemap::detail::Layer layer;
    layer.width = any_of(0, 1 << 20);
    layer.height = any_of(0, 1 << 20);
    layer.offset = Vector2{ any<float>(), any<float>() };
    return layer;
}
} // namespace

// Wherever in the world somebody asks -- at infinity, nowhere -- the cell is one of the layer's.
// PROVES src/rmp/tilemap/tilemap.cpp: cell_under, cell_coordinate, cell_w, cell_h
// WITH TEXT 4 UNWIND 6
// BREAKS src/rmp/tilemap/tilemap.cpp: `if (std::isnan(x) || std::isnan(y) || x < 0 || y < 0 || x >= layer.width ||` -> `if (x < 0 || y < 0 || x >= layer.width ||`
void prove_the_cell_under_a_point_is_in_the_layer() {
    rmp::tilemap::detail::MapData data;
    data.tile_width = any_of(0, 4096);
    data.tile_height = any_of(0, 4096);
    data.origin = Vector2{ any<float>(), any<float>() };
    const rmp::tilemap::detail::Layer layer = any_layer();
    int column = -1;
    int row = -1;
    if (rmp::cell_under(data, layer, Vector2{ any<float>(), any<float>() }, &column,
                        &row)) {
        RMP_HOLDS(column >= 0 && column < layer.width && row >= 0 && row < layer.height,
                  "a cell there is");
    }
}

// A layer whose file gave it fewer cells than its size says is read inside what it has.
// PROVES src/rmp/tilemap/tilemap.cpp: cell_index, gid_at, solid_cell, solid_cell_from_source
// WITH TEXT 4 UNWIND 6
// BREAKS src/rmp/tilemap/tilemap.cpp: `return at < layer.gids.size() ? layer.gids[at] : 0;` -> `return layer.gids[at];`
// BREAKS src/rmp/tilemap/tilemap.cpp: `return local < set.solid.size() && set.solid[local];` -> `return set.solid[local];`
void prove_a_cell_is_read_inside_the_layer() {
    rmp::tilemap::detail::MapData data;
    rmp::tilemap::detail::Layer layer = any_layer();
    const int cells = any_of(0, 4);
    for (int i = 0; i < cells; ++i) layer.gids.push_back(any<int>());
    rmp::tilemap::detail::Tileset set;
    set.first_gid = any_of(1, 1 << 30);
    set.last_gid = any_of(set.first_gid, 0x7FFFFFFF);
    const int solids = any_of(0, 3);
    for (int i = 0; i < solids; ++i) set.solid.push_back(any<bool>());
    data.tilesets.push_back(set);
    const int column = any<int>();
    const int row = any<int>();
    rmp::gid_at(layer, column, row);
    rmp::solid_cell(data, layer, column, row);
}

// The chunks a camera sees are ones the layer has, whatever the camera is looking at.
// PROVES src/rmp/tilemap/tilemap.cpp: chunk_span
// WITH TEXT 4 UNWIND 6
// BREAKS src/rmp/tilemap/tilemap.cpp: `const double cols = layer.chunk_columns - 1;` -> `const double cols = layer.chunk_columns;`
void prove_the_chunks_in_view_are_the_layers() {
    rmp::tilemap::detail::Layer layer;
    layer.chunk_columns = any_of(0, 65536);
    layer.chunk_rows = any_of(0, 65536);
    layer.chunk_width = any_of(1, 65536);
    layer.chunk_height = any_of(1, 65536);
    int c0 = 0;
    int r0 = 0;
    int c1 = 0;
    int r1 = 0;
    const Rectangle seen{ any<float>(), any<float>(), any<float>(), any<float>() };
    if (rmp::chunk_span(layer, seen, c0, r0, c1, r1)) {
        RMP_HOLDS(c0 >= 0 && c0 < layer.chunk_columns && c1 >= 0 &&
                      c1 < layer.chunk_columns,
                  "columns there are");
        RMP_HOLDS(r0 >= 0 && r0 < layer.chunk_rows && r1 >= 0 && r1 < layer.chunk_rows,
                  "rows there are");
    }
}

// PROVES src/rmp/tilemap/tilemap_internal.h: finite_float, size_float, size_int
// WITH TEXT 4 UNWIND 6
// BREAKS src/rmp/tilemap/tilemap_internal.h: `    if (std::isnan(value)) return 0;` -> ``
void prove_a_number_of_a_map_is_one_a_float_holds() {
    RMP_HOLDS(std::isfinite(rmp::tilemap::detail::finite_float(any<double>())),
              "a finite float");
    const float size = rmp::tilemap::detail::size_float(any<double>());
    RMP_HOLDS(size >= 0 && std::isfinite(size), "a size");
    RMP_HOLDS(rmp::tilemap::detail::size_int(any<int>()) >= 0, "a size");
}
