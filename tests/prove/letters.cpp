// Which code points are one letter with the one before: the table a formatter asks.
#include "prove.h"
#include "rmp/utils/letters.h"

// In a table of ranges in order, as Unicode's are: a code point is in it when it is in one of
// them, and in no other case, whatever the ranges and wherever it is.
// PROVES src/rmp/utils/letters.h: is_in
// WITH ITEMS 4 UNWIND 6
// BREAKS src/rmp/utils/letters.h: `(code << 10U) | 0x3FFU` -> `(code << 10U)`
// BREAKS src/rmp/utils/letters.h: `<= (range & 0x3FFU)` -> `< (range & 0x3FFU)`
// BREAKS src/rmp/utils/letters.h: `if (after == table.begin()) return false;` -> `if (after == table.end()) return false;`
void prove_a_code_is_in_the_table_when_a_range_has_it() {
    std::array<std::uint32_t, 3> table{};
    std::uint32_t from = 0; // where the next range may begin
    bool inside = false;
    const auto code = static_cast<std::uint32_t>(any_of(0, 0x10FFFF));
    for (std::uint32_t &range : table) {
        const auto first = static_cast<std::uint32_t>(any_of(0, 0x10FFFF));
        const auto more = static_cast<std::uint32_t>(any_of(0, 0x3FF));
        RMP_GIVEN(first >= from);
        range = (first << 10U) | more;
        from = first + more + 1;
        inside = inside || (code >= first && code <= first + more);
    }
    RMP_HOLDS(rmp::utils::detail::is_in(table, code) == inside,
              "in the table when in a range");
}
