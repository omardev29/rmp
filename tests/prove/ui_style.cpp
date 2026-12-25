// The colours between two colours, and the size a text is drawn at.
#include "prove.h"
#include "rmp/ui/style.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/style.cpp: mix_color
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/style.cpp: `if (t >= 1.0f) return b;` -> `if (t >= 1.0f) return a;`
void prove_a_colour_between_two_ends_at_each() {
    const Color a{ any<unsigned char>(), any<unsigned char>(), any<unsigned char>(),
                   any<unsigned char>() };
    const Color b{ any<unsigned char>(), any<unsigned char>(), any<unsigned char>(),
                   any<unsigned char>() };
    const Color first = mix_color(a, b, 0);
    const Color last = mix_color(a, b, 1);
    RMP_HOLDS(first.r == a.r && first.a == a.a && last.r == b.r && last.a == b.a,
              "one end and the other");
}

// Past either end, which an animation that overshoots asks for, a shade stays at that end: below
// 0 it would come back as nearly the brightest.
// PROVES src/rmp/ui/style.cpp: mix8
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/style.cpp: `    if (v < 0.0f) v = 0.0f;` -> ``
// BREAKS src/rmp/ui/style.cpp: `    if (v > 255.0f) v = 255.0f;` -> ``
// IKOS intervals
// IKOS BREAKS src/rmp/ui/style.cpp: `float v = static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t;` -> `float v;`
void prove_a_shade_past_an_end_is_that_end() {
    const float t = any<float>();
    RMP_GIVEN(t >= -1000 && t <= 1000);
    const int up = mix8(0, 255, t);
    const int down = mix8(255, 0, t);
    if (t <= 0) RMP_HOLDS(up == 0 && down == 255, "the first");
    if (t >= 1) RMP_HOLDS(up == 255 && down == 0, "the second");
}

// PROVES src/rmp/ui/style.cpp: resolve_size, size_ratio
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/style.cpp: `if (t.font_size <= 0.0f) return 1.0f;` -> `if (t.font_size < 0.0f) return 1.0f;`
void prove_a_text_has_a_size() {
    Theme theme;
    theme.font_size = any<float>();
    theme.font_size_small = any<float>();
    theme.font_size_large = any<float>();
    RMP_GIVEN(theme.font_size >= 0 && theme.font_size <= 1000);
    RMP_GIVEN(theme.font_size_small > 0 && theme.font_size_large > 0);
    RMP_GIVEN(theme.font_size == 0 || theme.font_size >= 1);
    RMP_GIVEN(theme.font_size_small <= 1000 && theme.font_size_large <= 1000);
    Sizing size;
    size.named = any<bool>();
    size.step = static_cast<rmp::ui::Size>(any_of(0, 2));
    size.units = any<float>();
    RMP_GIVEN(!(size.units > 1000));
    const float ratio = size_ratio(size, theme);
    RMP_HOLDS(ratio >= 0 && std::isfinite(ratio), "a size to draw at");
}
