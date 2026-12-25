// How small the picture of a blur gets.
#include "prove.h"
#include "rmp/ui/backdrop.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/backdrop.cpp: plan_blur
// WITH TEXT 4 ITEMS 2 UNWIND 12
// BREAKS src/rmp/ui/backdrop.cpp: `plan.divisor < frame_size && plan.divisor < BLUR_MAX_DIVISOR) {` -> `plan.divisor < frame_size) {`
// IKOS polyhedra
void prove_a_blur_is_done_in_a_few_halvings() {
    const BlurPlan plan = plan_blur(any<float>(), any<int>());
    RMP_HOLDS(plan.divisor >= 0 && plan.divisor <= BLUR_MAX_DIVISOR,
              "no smaller than a picture gets");
    RMP_HOLDS(plan.sigma >= 0 && std::isfinite(plan.sigma), "a distance");
}
