// The one scale a circle has.
#include "prove.h"
#include "rmp/scene/object_internal.h"

// PROVES src/rmp/scene/object_internal.h: circle_scale
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/scene/object_internal.h: `return x > y ? x : y;` -> `return x;`
// BREAKS src/rmp/scene/object_internal.h: `!std::isfinite(scale.x) || ` -> ``
void prove_a_circle_grows_by_its_longer_side() {
    const Vector2 scale{ any<float>(), any<float>() };
    const float by = rmp::circle_scale(scale);
    if (!std::isfinite(scale.x) || !std::isfinite(scale.y)) {
        RMP_HOLDS(by != by, "and none of one that is not two numbers");
        return;
    }
    RMP_HOLDS(by >= scale.x && by >= -scale.x && by >= scale.y && by >= -scale.y,
              "no side pokes out");
    RMP_HOLDS(by == rmp::circle_scale(Vector2{ -scale.y, scale.x }),
              "whichever way it is turned");
}
