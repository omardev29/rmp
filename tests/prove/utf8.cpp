// The text of a field, a character at a time, whatever bytes it has.
#include "prove.h"
#include "rmp/ui/controls.cpp"

namespace {
// What a field may hold: any bytes, as a save edited by hand or a clipboard has.
std::string any_bytes() {
    std::string text;
    const int size = any_of(0, 4);
    for (int i = 0; i < size; ++i) text.push_back(any<char>());
    return text;
}
} // namespace

// A character typed is one more, of one to four bytes, and taking it off leaves what there was.
// PROVES src/rmp/ui/controls.cpp: utf8_append, utf8_length, continues
// WITH TEXT 8 ITEMS 2
// BREAKS src/rmp/ui/controls.cpp: `text += byte(0x80U | ((cp >> 6U) & 0x3FU));\n        text += byte(0x80U | (cp & 0x3FU));\n    } else {` -> ``
void prove_a_typed_character_comes_off_whole() {
    std::string text = any_bytes();
    const std::string before = text;
    const int codepoint = any<int>();
    if (rmp::ui::detail::utf8_append(text, codepoint, 0)) {
        RMP_HOLDS(text.size() > before.size() && text.size() <= before.size() + 4,
                  "one to four bytes");
        RMP_HOLDS(rmp::ui::detail::utf8_length(text) ==
                      rmp::ui::detail::utf8_length(before) + 1,
                  "one more character");
        rmp::ui::detail::utf8_pop(text);
        RMP_HOLDS(text == before, "what there was");
    } else {
        RMP_HOLDS(text == before, "a refused one changes nothing");
    }
}

// Whatever bytes are in the field, backspace takes something off until there is nothing.
// PROVES src/rmp/ui/controls.cpp: utf8_pop
// WITH TEXT 8 ITEMS 2
// BREAKS src/rmp/ui/controls.cpp: `while (!text.empty() && continues(text.back())) text.pop_back();` -> `while (continues(text.back())) text.pop_back();`
void prove_backspace_always_ends() {
    std::string text = any_bytes();
    const std::size_t before = text.size();
    const bool took = rmp::ui::detail::utf8_pop(text);
    RMP_HOLDS(took == (before > 0) && (before == 0 || text.size() < before),
              "less than there was");
}

// PROVES src/rmp/ui/controls.cpp: utf8_truncate
// WITH TEXT 8 ITEMS 2
// BREAKS src/rmp/ui/controls.cpp: `if (seen == max_length) {` -> `if (seen > max_length) {`
// IKOS polyhedra
// IKOS BREAKS src/rmp/ui/controls.cpp: `i < text.size(); ++i) {\n        if (continues(text[i])) continue;\n        if (seen` -> `i <= text.size() + 1; ++i) {\n        if (continues(text[i])) continue;\n        if (seen`
void prove_a_cut_text_is_as_long_as_it_may_be() {
    std::string text = any_bytes();
    const int longest = any_of(1, 5);
    const bool cut = rmp::ui::detail::utf8_truncate(text, longest);
    RMP_HOLDS(rmp::ui::detail::utf8_length(text) <= longest, "no longer than it may be");
    if (cut)
        RMP_HOLDS(rmp::ui::detail::utf8_length(text) == longest,
                  "and not a character shorter");
}
