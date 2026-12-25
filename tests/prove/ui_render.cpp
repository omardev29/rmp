// What the interface's boxes are drawn with.
#include "prove.h"
#include "rmp/ui/render.cpp"

using namespace rmp::ui::detail;

// PROVES src/rmp/ui/render.cpp: corners_of, roundness, same_corners
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/render.cpp: `return radius > half ? half : radius;` -> `return radius;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/render.cpp: `return c.top_left / half;` -> `return (&c.top_left)[4] / half;`
void prove_a_corner_is_no_rounder_than_its_box() {
    const Clay_BoundingBox box{ 0, 0, any<float>(), any<float>() };
    RMP_GIVEN(std::isfinite(box.width) && std::isfinite(box.height));
    const Clay_CornerRadius asked{ any<float>(), any<float>(), any<float>(),
                                   any<float>() };
    RMP_GIVEN(!std::isnan(asked.topLeft) && !std::isnan(asked.topRight) &&
              !std::isnan(asked.bottomLeft) && !std::isnan(asked.bottomRight));
    const Corners corners = corners_of(asked, box);
    const float round = roundness(corners, box);
    RMP_HOLDS(round >= 0 && round <= 1, "a part of what there is");
    RMP_HOLDS(corners.bottom_right >= 0 && corners.bottom_left >= 0 &&
                  corners.top_right >= 0,
              "a radius");
    if (asked.topLeft == asked.topRight && asked.topLeft == asked.bottomLeft &&
        asked.topLeft == asked.bottomRight)
        RMP_HOLDS(same_corners(corners), "one asked for all, one for all");
}
