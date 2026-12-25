// A number of a script, in the type a game keeps it in.
#include "prove.h"
#include <limits>
#include <rmp/dialogue.h>

namespace {
// Any number a script comes to, in a type a game keeps it in.
template <class U> void in_a_type() {
    const float number = any<float>();
    const U kept = rmp::detail::dialogue_number<U>(number);
    if (number >= 0) RMP_HOLDS(kept >= 0, "a positive one stays positive");
    if (number >= 1 && number <= 100)
        RMP_HOLDS(static_cast<float>(kept) <= number, "what fits is cut, not changed");
}
} // namespace

// PROVES include/rmp/dialogue.h: dialogue_number
// BREAKS include/rmp/dialogue.h: `if (n >= static_cast<float>(Limits::max())) return Limits::max();` -> `if (n > static_cast<float>(Limits::max())) return Limits::max();`
// IKOS intervals
// IKOS BREAKS include/rmp/dialogue.h: `if (n >= static_cast<float>(Limits::max())) return Limits::max();` -> `U most; if (n >= static_cast<float>(Limits::max())) return most;`
void prove_a_scripts_number_fits_the_games_type() {
    in_a_type<int>();
    in_a_type<unsigned>();
    in_a_type<std::int16_t>();
    in_a_type<std::uint8_t>();
    in_a_type<std::int64_t>();
    in_a_type<std::uint64_t>();
}
