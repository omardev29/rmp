// Where the world goes on the screen.
#include "prove.h"
#include "rmp/app/stretch.cpp"

namespace {
bool finite(float v) { return std::isfinite(v); }
} // namespace

// Whatever a window says its size is -- nothing, less than nothing, not a number -- the world goes
// somewhere, at a scale a camera can divide by.
// PROVES src/rmp/app/stretch.cpp: world_viewport
// BREAKS src/rmp/app/stretch.cpp: `if (!(s > 0)) return` -> `if (s < 0) return`
// BREAKS src/rmp/app/stretch.cpp: `const float w = std::fmin(DESIGN_W * s, screen.x);` -> `const float w = DESIGN_W * s;`
// IKOS intervals
// IKOS BREAKS src/rmp/app/stretch.cpp: `const float sy = screen.y / DESIGN_H;` -> `float sy;`
void prove_the_world_is_on_the_screen() {
    const Vector2 screen{ any<float>(), any<float>() };
    const rmp::app::detail::WorldViewport at =
        rmp::app::detail::world_viewport(any<rmp::app::Stretch>(), screen);
    RMP_HOLDS(at.scale > 0 && finite(at.scale), "a scale to divide by");
    RMP_HOLDS(finite(at.area.x) && finite(at.area.y) && finite(at.area.width) &&
                  finite(at.area.height),
              "a rectangle of numbers");
    RMP_HOLDS(at.area.width >= 0 && at.area.height >= 0, "a rectangle with a size");
    if (screen.x > 0 && screen.y > 0 && finite(screen.x) && finite(screen.y)) {
        RMP_HOLDS(at.area.x >= 0 && at.area.y >= 0, "its bars are on the screen");
    }
}

// A number past the last mode is none, and leaves the one in use.
// PROVES src/rmp/app/stretch.cpp: set_stretch, stretch
// BREAKS src/rmp/app/stretch.cpp: `    RMP_REPORT_ONCE("APP: set_stretch(%d) is no mode` -> `    world.mode = mode; RMP_REPORT_ONCE("APP: set_stretch(%d) is no mode`
// IKOS intervals
void prove_a_mode_that_is_none_changes_nothing() {
    rmp::app::set_stretch(static_cast<rmp::app::Stretch>(any_of(0, 2)));
    rmp::app::set_stretch(any<rmp::app::Stretch>());
    const int now = static_cast<int>(rmp::app::stretch());
    RMP_HOLDS(now >= 0 && now <= 2, "a mode there is");
}
