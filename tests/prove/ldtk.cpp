// The numbers of an LDtk file, which are doubles whatever they count.
#include "prove.h"
#include "rmp/tilemap/ldtk.cpp"

using namespace rmp::tilemap::detail;

// PROVES src/rmp/tilemap/ldtk.cpp: as_int, cell_of
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/tilemap/ldtk.cpp: `if (std::isnan(value)) return 0;` -> ``
// BREAKS src/rmp/tilemap/ldtk.cpp: `if (!std::isfinite(c) || c < 0 || c >= limit) return false;` -> `if (c < 0 || c > limit) return false;`
void prove_a_cell_of_the_file_is_one_of_the_map() {
    const int number = as_int(any<double>());
    (void)number;
    int cell = -1;
    const int limit = any<int>();
    if (cell_of(any<double>(), any<int>(), limit, &cell)) {
        RMP_HOLDS(cell >= 0 && cell < limit, "one that is there");
    }
}
