// What a camera makes of the numbers a game gives it.
#include "prove.h"
#include "rmp/scene/camera.cpp"

// Whatever a game writes in Camera::zoom, what divides by it is between a thousandth and a thousand.
// PROVES src/rmp/scene/camera.cpp: usable_zoom, pixels_per_unit
// BREAKS src/rmp/scene/camera.cpp: `if (!(zoom > 0) || zoom == INF) return 1.0f;` -> `if (zoom <= 0 || zoom == INF) return 1.0f;`
// BREAKS src/rmp/scene/camera.cpp: `return std::clamp(zoom, MIN_ZOOM, MAX_ZOOM);` -> `return std::min(zoom, MAX_ZOOM);`
void prove_a_zoom_is_always_one_to_divide_by() {
    const float zoom = rmp::usable_zoom(any<float>());
    RMP_HOLDS(zoom >= 1.0f / 1024 && zoom <= 1024, "a zoom of the range");
    const float scale = any<float>();
    RMP_GIVEN(scale > 0 && scale <= 1e6f && scale >= 1e-6f);
    const float ppu = rmp::pixels_per_unit(any<float>(), scale);
    RMP_HOLDS(ppu > 0 && std::isfinite(ppu), "pixels to a unit");
}

// PROVES src/rmp/scene/camera.cpp: usable_position, usable_rotation, finite
// BREAKS src/rmp/scene/camera.cpp: `return std::isfinite(degrees) ? degrees : 0.0f;` -> `return std::isnan(degrees) ? 0.0f : degrees;`
// IKOS intervals
// IKOS BREAKS src/rmp/scene/camera.cpp: `std::isfinite(p.y) ? p.y : HOME.y };` -> `std::isfinite(p.y) ? p.y : (&HOME)[1].y };`
void prove_a_position_and_a_turn_are_numbers() {
    const Vector2 at = rmp::usable_position(Vector2{ any<float>(), any<float>() });
    RMP_HOLDS(rmp::finite(at),
              "a position that is not a number is the middle of the design");
    RMP_HOLDS(std::isfinite(rmp::usable_rotation(any<float>())),
              "a turn that is not a number is none");
}

// A shake never puts the camera at infinity.
// PROVES src/rmp/scene/camera.cpp: shaken
// BREAKS src/rmp/scene/camera.cpp: `return std::isfinite(sum) ? sum : at;` -> `return sum;`
// IKOS intervals
// IKOS BREAKS src/rmp/scene/camera.cpp: `const float sum = at + by;` -> `float sum;`
void prove_a_shake_leaves_a_number() {
    const float at = any<float>();
    const float by = any<float>();
    RMP_GIVEN(std::isfinite(at) && std::isfinite(by));
    RMP_HOLDS(std::isfinite(rmp::shaken(at, by)), "a shaken position");
}

// Part of the way from one place to another is a number, however far apart the two are. The part is one
// of 65: a solver takes a product of any two floats bit by bit, and does not end.
// PROVES src/rmp/scene/camera.cpp: approach
// BREAKS src/rmp/scene/camera.cpp: `if (std::isfinite(at)) return at;` -> `return at;`
// IKOS intervals
// IKOS BREAKS src/rmp/scene/camera.cpp: `const float at = from + (to - from) * t;` -> `float at;`
void prove_a_follow_step_is_a_number() {
    const float from = any<float>();
    const float to = any<float>();
    const float t = static_cast<float>(any_of(0, 64)) / 64;
    RMP_GIVEN(std::isfinite(from) && std::isfinite(to));
    const float at = rmp::approach(from, to, t);
    RMP_HOLDS(std::isfinite(at), "a step of a follow");
    if (t == 1) RMP_HOLDS(at == to, "the whole way is the target itself");
}

// Limits of any kind -- a NaN edge, an infinite size, none -- leave a position that is a number.
// PROVES src/rmp/scene/camera.cpp: clamp_to
// BREAKS src/rmp/scene/camera.cpp: `if (!(size > 0) || !std::isfinite(size) || !std::isfinite(lo_edge)) return at;` -> `if (size <= 0) return at;`
// IKOS intervals
// IKOS BREAKS src/rmp/scene/camera.cpp: `const float lo = lo_edge + view / 2;` -> `float lo;`
void prove_limits_leave_a_number() {
    const Vector2 at{ any<float>(), any<float>() };
    RMP_GIVEN(rmp::finite(at));
    const Rectangle limits{ any<float>(), any<float>(), any<float>(), any<float>() };
    const float w = any<float>();
    const float h = any<float>();
    RMP_GIVEN(w > 0 && h > 0 && w <= 1e30f && h <= 1e30f);
    RMP_GIVEN(!(limits.x > 1e30f) && !(limits.x < -1e30f) && !(limits.width > 1e30f));
    RMP_GIVEN(!(limits.y > 1e30f) && !(limits.y < -1e30f) && !(limits.height > 1e30f));
    RMP_HOLDS(rmp::finite(rmp::clamp_to(at, limits, w, h)),
              "a position inside its limits");
}
