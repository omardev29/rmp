// A colour written in a text, whatever is written.
#include "prove.h"
#include "rmp/ui/rich.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/rich.cpp: hex, parse_color
// WITH TEXT 10 ITEMS 2 UNWIND 12
// BREAKS src/rmp/ui/rich.cpp: `(s.size() == 7 || s.size() == 9)) {` -> `(s.size() >= 6)) {`
void prove_a_colour_is_read_inside_its_text() {
    char said[9];
    for (char &c : said) c = any<char>();
    const auto size = any_of<std::size_t>(0, 9);
    const std::string_view text(static_cast<const char *>(said), size);
    const auto color = parse_color(text);
    if (size > 0 && said[0] == '#')
        RMP_HOLDS(color.has_value() == (size == 7 || size == 9), "#rrggbb or #rrggbbaa");
    RMP_HOLDS(hex(any<char>()) < 16, "a digit of sixteen");
}
