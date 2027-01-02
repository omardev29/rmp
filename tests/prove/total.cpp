// src/rmp/container/total.h: what src/rmp asks of a FixedVector never ends the program, whatever is
// in it, full and empty, and whatever number it is asked by; and its answer is the right one.
#include "prove.h"
#include "rmp/container/container.cpp"
#include "rmp/container/total.h"

using rmp::container::FixedVector;

namespace {

constexpr std::size_t ROOM = 3;

// Any of them: as many as there may be, each anything. And the same, written plainly.
struct Both {
    FixedVector<int, ROOM> real;
    int values[ROOM] = {};
    std::size_t size = 0;
};

Both any_both() {
    Both both;
    const auto count = any_of<std::size_t>(0, ROOM);
    for (std::size_t i = 0; i < count; ++i) {
        both.values[i] = any<int>();
        RMP_HOLDS(both.real.try_push_back(both.values[i]), "there is room for it");
        ++both.size;
    }
    return both;
}

void same(const FixedVector<int, ROOM> &real, const int (&values)[ROOM],
          const std::size_t size) {
    RMP_HOLDS(real.size() == size, "as many");
    std::size_t i = 0;
    for (const int one : real) {
        RMP_HOLDS(one == values[i], "and the same, in the same order");
        ++i;
    }
}

} // namespace

// PROVES src/rmp/container/total.h: at_of, last_of
// WITH ITEMS 4 UNWIND 6
// BREAKS src/rmp/container/total.h: `if (index >= all.size()) return std::nullopt;` -> `if (index > all.size()) return std::nullopt;`
// BREAKS src/rmp/container/total.h: `    if (all.empty()) return std::nullopt;\n    return all.back();` -> `    return all.back();`
void prove_reading_one_has_an_answer() {
    const Both both = any_both();
    const auto index = any<std::size_t>();
    const std::optional<int> one = rmp::detail::at_of(both.real, index);
    RMP_HOLDS(one.has_value() == (index < both.size), "there is one where there is one");
    if (one) RMP_HOLDS(*one == both.values[index], "and it is that one");
    const std::optional<int> last = rmp::detail::last_of(both.real);
    RMP_HOLDS(last.has_value() == (both.size > 0),
              "there is a last one when there is any");
    if (last) RMP_HOLDS(*last == both.values[both.size - 1], "and it is the last");
    same(both.real, both.values, both.size);
}

// PROVES src/rmp/container/total.h: take_last, with_last
// WITH ITEMS 4 UNWIND 6
// BREAKS src/rmp/container/total.h: `    if (all.empty()) return std::nullopt;\n    std::optional<T> last` -> `    std::optional<T> last`
// BREAKS src/rmp/container/total.h: `    all.pop_back();\n    return last;` -> `    return last;`
// BREAKS src/rmp/container/total.h: `    if (all.empty()) return false;` -> ``
void prove_taking_and_changing_the_last_has_an_answer() {
    Both both = any_both();
    const int value = any<int>();
    if (any<bool>()) {
        const std::optional<int> taken = rmp::detail::take_last(both.real);
        RMP_HOLDS(taken.has_value() == (both.size > 0), "one is taken when there is any");
        if (taken) {
            --both.size;
            RMP_HOLDS(*taken == both.values[both.size], "and it is the last");
        }
    } else {
        const bool there =
            rmp::detail::with_last(both.real, [value](int &one) { one = value; });
        RMP_HOLDS(there == (both.size > 0), "it is done when there is one");
        if (there) both.values[both.size - 1] = value;
    }
    same(both.real, both.values, both.size);
}

// PROVES src/rmp/container/total.h: drop_if
// WITH ITEMS 4 UNWIND 6
// BREAKS src/rmp/container/total.h: `if (kept != i) all[kept] = std::move(all[i]);` -> ``
// BREAKS src/rmp/container/total.h: `while (all.size() > kept) all.pop_back();` -> ``
// BREAKS src/rmp/container/total.h: `while (all.size() > kept)` -> `while (all.size() >= kept)`
void prove_what_stays_is_what_was_not_to_go() {
    Both both = any_both();
    const int pivot = any<int>();
    rmp::detail::drop_if(both.real, [pivot](const int one) { return one < pivot; });
    int kept[ROOM] = {};
    std::size_t size = 0;
    for (std::size_t i = 0; i < both.size; ++i) {
        if (both.values[i] < pivot) continue;
        kept[size] = both.values[i];
        ++size;
    }
    same(both.real, kept, size);
}
