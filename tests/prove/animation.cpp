// A sprite's animation: the frame it is at, whatever time passes.
#include "prove.h"
#include "rmp/assets/animation.cpp"

using namespace rmp;
using namespace rmp::animation::detail;

// PROVES src/rmp/assets/animation.cpp: lap_of
// WITH TEXT 2 ITEMS 3 UNWIND 6
// BREAKS src/rmp/assets/animation.cpp: `if (!(hold > 0)) return 0;` -> ``
void prove_a_lap_takes_some_time_or_none() {
    SheetData sheet;
    for (int i = 0; i < 3; ++i) {
        SheetFrame frame;
        frame.seconds = any<float>();
        sheet.frames.push_back(frame);
    }
    const int first = any_of(0, 2);
    const float lap = lap_of(sheet, first, any_of(first, 2), any<bool>());
    RMP_HOLDS(lap >= 0, "never less than none");
}
