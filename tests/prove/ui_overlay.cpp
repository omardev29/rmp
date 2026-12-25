// What an overlay is asked to be, for any number a game writes.
#include "prove.h"
#include "rmp/ui/overlay.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/overlay.cpp: checked_dim, checked_blur
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/overlay.cpp: `if (dim >= 0.0f && dim <= 1.0f) return dim;` -> `if (!(dim < 0.0f) && !(dim > 1.0f)) return dim;`
// BREAKS src/rmp/ui/overlay.cpp: `if (blur >= 0.0f && std::isfinite(blur)) return blur;` -> `if (blur >= 0.0f) return blur;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/overlay.cpp: `    const float used =\n        std::isnan(dim) ? OverlayOptions{}.dim : (dim < 0.0f ? 0.0f : 1.0f);` -> `    float used;`
void prove_a_veil_is_between_clear_and_black() {
    const float dim = checked_dim(any<float>());
    RMP_HOLDS(dim >= 0 && dim <= 1, "a veil");
    const float blur = checked_blur(any<float>());
    RMP_HOLDS(blur >= 0 && std::isfinite(blur), "a distance");
}
