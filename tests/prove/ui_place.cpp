// Where a tooltip goes, and what an overlay is asked to be.
#include "prove.h"
#include "rmp/ui/tooltip.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// A tip that sticks out is moved back until it does not, if the screen has room for it.
// PROVES src/rmp/ui/tooltip.cpp: onto_screen
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/tooltip.cpp: `if (start < 0 || size > extent) return -start;` -> `if (start < 0) return -start;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/tooltip.cpp: `const float over = (start + size) - extent;` -> `float over;`
void prove_a_tip_is_moved_onto_the_screen() {
    const float start = any<float>();
    const float size = any<float>();
    const float extent = any<float>();
    RMP_GIVEN(start >= -10000 && start <= 10000 && size >= 0 && size <= 10000 &&
              extent > 0 && extent <= 10000);
    const float moved = start + onto_screen(start, size, extent);
    RMP_HOLDS(moved > -1, "it begins on the screen");
    if (size > extent) RMP_HOLDS(moved == 0, "one too big begins at the edge");
}

// PROVES src/rmp/ui/tooltip.cpp: opposite, above_or_below, attach_for
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/ui/tooltip.cpp: `            o = Align::BOTTOM_LEFT;` -> `            o = Align::BOTTOM_RIGHT;`
// IKOS intervals
// IKOS BREAKS src/rmp/ui/tooltip.cpp: `Align o = side; // CENTER is its own` -> `Align o;`
void prove_the_other_side_of_the_other_side_is_this_one() {
    const auto side = static_cast<Align>(any_of(0, 8));
    RMP_HOLDS(opposite(opposite(side)) == side, "there and back");
    RMP_HOLDS(above_or_below(opposite(side)) == above_or_below(side),
              "and on the same axis");
    const Attach a = attach_for(side);
    const Attach b = attach_for(opposite(side));
    RMP_HOLDS(a.dx == -b.dx && a.dy == -b.dy, "away from the control, the other way");
}
