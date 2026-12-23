// The one scale a circle has.
#include "prove.h"
#include "rmp/scene/object_internal.h"

// PROVES src/rmp/scene/object_internal.h: circle_scale
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/scene/object_internal.h: `return x > y ? x : y;` -> `return x;`
void prove_a_circle_grows_by_its_longer_side() {
    const Vector2 scale{ any<float>(), any<float>() };
    RMP_GIVEN(scale.x == scale.x && scale.y == scale.y);
    const float by = rmp::circle_scale(scale);
    RMP_HOLDS(by >= scale.x && by >= -scale.x && by >= scale.y && by >= -scale.y,
              "no side pokes out");
    RMP_HOLDS(by == rmp::circle_scale(Vector2{ -scale.y, scale.x }),
              "whichever way it is turned");
}
