// The boxes at a point of the screen, one over another.
#include "prove.h"
#include "rmp/ui/at.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/at.cpp: box_z
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/ui/at.cpp: `(nth < MAX_BOXES ? nth : MAX_BOXES - 1)` -> `nth`
// IKOS intervals
void prove_a_box_is_over_the_ones_before_it_and_under_the_menus() {
    const int nth = any_of(0, 1000000);
    const std::int16_t z = box_z(nth);
    RMP_HOLDS(z >= FIRST_AT_Z && z < FIRST_AT_Z + MAX_BOXES,
              "one of the places there are");
    if (nth > 0) RMP_HOLDS(z >= box_z(nth - 1), "in the order they were made");
}

// raylib's, which divides by a zoom and turns by an angle: any answer at all.
Vector2 GetWorldToScreen2D(Vector2, Camera2D) {
    return Vector2{ any<float>(), any<float>() };
}

// Whatever raylib answers for a point of the world and a camera of any kind.
// PROVES src/rmp/ui/at.cpp: world_to_screen, kept
// WITH TEXT 4 ITEMS 2 UNWIND 4
// BREAKS src/rmp/ui/at.cpp: `return Vector2{ kept(p.x), kept(p.y) };` -> `return Vector2{ kept(p.x), p.y };`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/at.cpp: `return Vector2{ kept(p.x), kept(p.y) };` -> `return Vector2{ kept(p.x), kept((&p + 1)->x) };`
void prove_a_point_of_the_world_is_a_place_an_int_can_say() {
    const Vector2 at = world_to_screen(Vector2{ any<float>(), any<float>() }, Camera2D{});
    RMP_HOLDS(std::fabs(at.x) <= FAR_AWAY && std::fabs(at.y) <= FAR_AWAY,
              "near enough for pixels");
}
