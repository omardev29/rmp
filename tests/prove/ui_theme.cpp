// A theme of the game's own, whatever is in it.
#include "prove.h"
#include "rmp/ui/theme.cpp"

using namespace rmp::ui;

// PROVES src/rmp/ui/theme.cpp: keep
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/ui/theme.cpp: `if (metric >= 0.0f && metric <= most) return;` -> `if (!(metric < 0.0f) && !(metric > most)) return;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/theme.cpp: `    metric = fallback;\n}` -> `    (&metric)[1] = fallback;\n}`
void prove_a_metric_of_a_theme_is_a_length() {
    float metric = any<float>();
    const float before = metric;
    keep(metric, 8.0f, MOST_UNITS, "gap");
    RMP_HOLDS(metric >= 0 && metric <= MOST_UNITS, "one the interface can have");
    if (before >= 0 && before <= MOST_UNITS)
        RMP_HOLDS(metric == before, "and the game's own when it is");
}
