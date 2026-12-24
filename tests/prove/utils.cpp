// The reader of a format, which is asked while the game compiles and again while it runs, and
// the letters of a text of any bytes.
#include "prove.h"
#include "rmp/utils/utils.cpp"

using namespace rmp::utils::detail;

// PROVES include/rmp/utils.h: number, peek
// WITH TEXT 8 ITEMS 2 UNWIND 10
// BREAKS include/rmp/utils.h: `if (n > 99'999) {` -> `if (false) {`
void prove_a_number_in_the_braces_fits_an_int() {
    char text[8];
    Reader reader{ .text = std::string_view(text, any_of<std::size_t>(0, 8)) };
    const int n = reader.number();
    RMP_HOLDS(n >= 0 && n <= 999'999, "or it is refused");
    RMP_HOLDS(reader.at <= reader.text.size(), "and nothing past the end is read");
}

// PROVES include/rmp/utils.h: spec, size, argument
// WITH TEXT 5 ITEMS 2 UNWIND 7
// BREAKS include/rmp/utils.h: `at + ahead < text.size()` -> `at + ahead <= text.size()`
void prove_what_is_after_the_colon_ends_inside_the_text() {
    char text[5];
    Reader reader{ .text = std::string_view(text, any_of<std::size_t>(0, 5)) };
    const Spec spec = reader.spec(any<bool>());
    RMP_HOLDS(reader.at <= reader.text.size(), "it stops where the text does");
    RMP_HOLDS(spec.width >= 0 && spec.precision >= -1, "with sizes that are sizes");
    RMP_HOLDS(spec.fill.size() >= 1 && spec.fill.size() <= 4,
              "and one letter to fill with");
}

// PROVES src/rmp/utils/utils.cpp: letter_at
// WITH TEXT 5 ITEMS 2 UNWIND 7
// BREAKS src/rmp/utils/utils.cpp: `if (at + size > text.size()) return out;` -> ``
void prove_a_letter_is_inside_its_text() {
    char text[5];
    const std::string_view all(text, any_of<std::size_t>(1, 5));
    const std::size_t at = any_of<std::size_t>(0, 4);
    RMP_GIVEN(at < all.size());
    const Letter letter = letter_at(all, at);
    RMP_HOLDS(letter.bytes.size() >= 1 && at + letter.bytes.size() <= all.size(),
              "all of it");
    RMP_HOLDS(!letter.valid || letter.code < 0x200000, "and the number UTF-8 can write");
    RMP_HOLDS(!letter.valid || letter.bytes.size() == letter_size(all[at]),
              "and never a half");
}

// PROVES src/rmp/internal.h: counted
// WITH TEXT 4 ITEMS 4 UNWIND 6
// BREAKS src/rmp/internal.h: `if (first == nullptr || count <= 0) return {};` -> `if (first == nullptr) return {};`
void prove_what_a_c_library_counted_is_a_span_of_that_many() {
    int items[4];
    const int count = any_of<int>(-4, 4);
    const auto span = rmp::detail::counted(any<bool>() ? items : nullptr, count);
    RMP_HOLDS(span.size() <= 4, "less than nothing is nothing");
    for (std::size_t i = 0; i < span.size(); ++i) span[i] = 1;
}
