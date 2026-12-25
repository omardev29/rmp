// The values a dialogue counts with.
#include "prove.h"
#include "rmp/dialogue/yarn_value.cpp"

using namespace rmp::yarn;

// PROVES src/rmp/dialogue/yarn_value.cpp: word_is
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/dialogue/yarn_value.cpp: `if (a.size() != b.size()) return false;` -> ``
// IKOS polyhedra
void prove_a_word_is_itself_in_any_case() {
    char one[4];
    char other[4];
    any_bytes(one);
    any_bytes(other);
    const std::string_view a(one, any_of<std::size_t>(0, 4));
    const std::string_view b(other, any_of<std::size_t>(0, 4));
    const bool same = word_is(a, b);
    RMP_HOLDS(same == word_is(b, a), "either way round");
    RMP_HOLDS(word_is(a, a), "and itself");
    if (same) RMP_HOLDS(a.size() == b.size(), "letter by letter");
}

// PROVES src/rmp/dialogue/yarn_value.cpp: whole
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/dialogue/yarn_value.cpp: `if (n >= PAST) return std::numeric_limits<int>::max();` -> `if (n > PAST) return std::numeric_limits<int>::max();`
// BREAKS src/rmp/dialogue/yarn_value.cpp: `if (std::isnan(n)) return 0;` -> ``
// IKOS intervals
// IKOS BREAKS src/rmp/dialogue/yarn_value.cpp: `if (n < -PAST) return std::numeric_limits<int>::min();` -> `int least; if (n < -PAST) return least;`
void prove_a_number_of_a_script_is_a_whole_one() {
    const float n = any<float>();
    const int kept = whole(n);
    if (n >= 0)
        RMP_HOLDS(kept >= 0 && static_cast<float>(kept) <= n, "no further than it");
    if (n <= 0)
        RMP_HOLDS(kept <= 0 &&
                      (static_cast<float>(kept) >= n ||
                       kept == std::numeric_limits<int>::min()),
                  "either way");
}
