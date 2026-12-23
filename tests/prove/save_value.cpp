// The numbers of a save. Its table of keys is too much for a solver: tests/property/value_prop.cpp has it.
#include "prove.h"
#include "rmp/save/value.cpp"

// Any number a save has -- 1e300, a NaN -- is an int and a float a game can use.
// PROVES src/rmp/save/value.cpp: as_int, as_float
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/save/value.cpp: `if (_number >= static_cast<double>(INT_MAX)) return INT_MAX;` -> `if (_number > static_cast<double>(INT_MAX) + 1) return INT_MAX;`
void prove_a_number_of_a_save_is_one_a_game_can_use() {
    const double number = any<double>();
    const rmp::Value value(number);
    const int whole = value.as_int(7);
    if (std::isnan(number)) RMP_HOLDS(whole == 7, "not a number is the fallback");
    if (std::isfinite(number))
        RMP_HOLDS(std::isfinite(value.as_float()), "a finite one stays finite");
}
