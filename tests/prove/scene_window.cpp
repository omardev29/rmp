// The size RAY_TEST_WINDOW asks a run for.
#include "prove.h"
#include "rmp/scene/scene.cpp"

// PROVES src/rmp/scene/scene.cpp: parse_test_window
// WITH TEXT 12 ITEMS 2 UNWIND 14
// BREAKS src/rmp/scene/scene.cpp: `if (digits.empty() || digits.size() > 5) return std::nullopt;` -> `if (digits.empty()) return std::nullopt;`
void prove_a_window_size_is_one_or_none() {
    char letters[12];
    const auto length = any_of<std::size_t>(0, 12);
    const auto size =
        rmp::scenes::detail::parse_test_window(std::string_view(letters, length));
    if (size) {
        RMP_HOLDS(size->width >= 16 && size->width <= 16384 && size->height >= 16 &&
                      size->height <= 16384,
                  "a window there can be");
        RMP_HOLDS(length >= 5, "written out");
    }
}
