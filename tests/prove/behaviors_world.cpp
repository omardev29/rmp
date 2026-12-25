// An object in an area, on its edge and out of it.
#include "prove.h"
#include "rmp/behavior/behaviors_world.cpp"

using namespace rmp;
using namespace rmp::behavior;

// PROVES src/rmp/behavior/behaviors_world.cpp: wholly_within, contains_point
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors_world.cpp: `inner.x + inner.width <= outer.x + outer.width &&` -> ``
// IKOS intervals
// IKOS BREAKS src/rmp/behavior/behaviors_world.cpp: `inner.y + inner.height <= outer.y + outer.height;` -> `inner.y + inner.height <= outer.y + (&outer + 1)->height;`
void prove_what_is_inside_has_every_corner_inside() {
    const auto place = [] { return static_cast<float>(any_of(-60, 60)); };
    const Rectangle inner{ place(), place(), place(), place() };
    const Rectangle outer{ place(), place(), place(), place() };
    if (wholly_within(inner, outer)) {
        RMP_HOLDS(contains_point(outer, Vector2{ inner.x, inner.y }), "one corner");
        RMP_HOLDS(contains_point(
                      outer, Vector2{ inner.x + inner.width, inner.y + inner.height }),
                  "and the other");
    }
}
