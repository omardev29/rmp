// The clock: how long a frame may take, and the watch over vsync.
#include "prove.h"
#include "rmp/app/clock.cpp"

// PROVES src/rmp/app/clock.cpp: clamp_delta
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/app/clock.cpp: `if (!(raw >= 0) || !std::isfinite(raw)) return 0.0f;` -> `if (raw < 0) return 0.0f;`
// IKOS intervals
// IKOS BREAKS src/rmp/app/clock.cpp: `const bool ceiling = max > 0 && std::isfinite(max);` -> `bool ceiling;`
void prove_a_step_is_a_time_that_passes() {
    const float most = any<float>();
    const float step = rmp::app::detail::clamp_delta(any<float>(), most);
    RMP_HOLDS(std::isfinite(step) && step >= 0, "a number of seconds");
    if (most > 0 && std::isfinite(most))
        RMP_HOLDS(step <= most, "no longer than the longest");
}

// Whatever the frames took, the median is of one of them, and the cap is the screen's rate or none.
// PROVES src/rmp/app/clock.cpp: vsync_cap, median_of
// WITH TEXT 4 ITEMS 4 UNWIND 40
// BREAKS src/rmp/app/clock.cpp: `const std::size_t n = std::min(seconds.size(), sorted.size());` -> `const std::size_t n = seconds.size() + 1;`
void prove_a_cap_is_the_screens_rate_or_none() {
    std::array<float, 3> took{};
    for (float &t : took) t = any<float>();
    const int refresh = any<int>();
    const int cap = rmp::app::detail::vsync_cap(
        std::span<const float>(took).first(any_of<std::size_t>(0, 3)), refresh);
    RMP_HOLDS(cap == 0 || (cap == refresh && cap > 0), "the screen's, or none");
}
