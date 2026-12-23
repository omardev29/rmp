// The letters a mark of a line is counted in.
#include "prove.h"
#include "rmp/dialogue/yarn_markup.cpp"

using namespace rmp::yarn;

// PROVES src/rmp/dialogue/yarn_markup.cpp: code_points
// WITH TEXT 6 ITEMS 2 UNWIND 8
// BREAKS src/rmp/dialogue/yarn_markup.cpp: `if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++n;` -> `if (c < 0x80) ++n;`
void prove_a_text_has_the_letters_of_its_halves() {
    char letters[6];
    const auto length = any_of<std::size_t>(0, 6);
    const auto cut = any_of<std::size_t>(0, 6);
    RMP_GIVEN(cut <= length);
    const std::string_view all(letters, length);
    const int n = code_points(all);
    RMP_HOLDS(n >= 0 && n <= static_cast<int>(length), "no more than its bytes");
    RMP_HOLDS(n == code_points(all.substr(0, cut)) + code_points(all.substr(cut)),
              "wherever it is cut");
    for (const char c : all) {
        if (static_cast<unsigned char>(c) < 0x80)
            RMP_HOLDS(n >= 1, "a plain letter is one");
    }
    // An accent, a Greek or a Cyrillic letter: two bytes in UTF-8, whichever it is.
    const int letter = any_of(0x80, 0x7FF);
    const char two[] = { static_cast<char>(0xC0 | (letter >> 6)),
                         static_cast<char>(0x80 | (letter & 0x3F)) };
    RMP_HOLDS(code_points(std::string_view(two, 2)) == 1, "a letter of two bytes is one");
}
