// The behaviors' arithmetic, whatever a game puts in their fields.
#include "prove.h"
#include "rmp/behavior/behaviors.cpp"

// What an object is asked of its behaviors is answered by files these proofs do not read. It is asked
// after a callback, and none of them gives one: this object has no behavior.
int rmp::detail::next_type_id() { return 1; }
void *rmp::detail::find_behavior(const Object &, int) { return nullptr; }

using namespace rmp::behavior;
using namespace rmp::behavior::detail;

// Hits and cures of any size, one after another, leave an amount of life there can be.
// PROVES src/rmp/behavior/behaviors.cpp: damage, heal
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors.cpp: `const std::int64_t left = static_cast<std::int64_t>(hp) - amount;` -> `const std::int64_t left = hp - amount;`
// BREAKS src/rmp/behavior/behaviors.cpp: `const std::int64_t healed = static_cast<std::int64_t>(hp) + amount;` -> `const std::int64_t healed = hp + amount;`
// IKOS intervals
void prove_life_is_never_less_than_none_once_hit() {
    Health health;
    health.hp = any<int>();
    health.max_hp = any<int>();
    health.destroy_on_death = false;
    rmp::Object self;
    for (int i = 0; i < 3; ++i) {
        const int before = health.hp;
        const int amount = any<int>();
        if (any<bool>()) {
            const bool hit = health.damage(self, amount);
            RMP_HOLDS(hit ? health.hp >= 0 && (health.hp < before || before <= 0)
                          : health.hp == before,
                      "less, and not below none");
        } else {
            health.heal(amount);
            RMP_HOLDS(health.hp == before || health.hp <= health.max_hp,
                      "no more than there may be");
        }
    }
}

// PROVES src/rmp/behavior/behaviors.cpp: seconds_of, spawner_cap
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors.cpp: `if (std::isfinite(delta) && delta >= 0) return delta;` -> `if (!(delta < 0)) return delta;`
// IKOS intervals
// IKOS BREAKS src/rmp/behavior/behaviors.cpp: `if (max_alive <= MAX_SPAWNED) return max_alive;` -> `if (max_alive <= MAX_SPAWNED + 1) return max_alive;`
void prove_a_frame_is_a_number_of_seconds() {
    const float seconds = seconds_of(any<float>());
    RMP_HOLDS(std::isfinite(seconds) && seconds >= 0, "a time that passes");
    RMP_HOLDS(spawner_cap(any<int>()) <= MAX_SPAWNED, "no more than a spawner tracks");
}

// PROVES src/rmp/behavior/behaviors.cpp: approach
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors.cpp: `if (current < target) return current + step > target ? target : current + step;` -> `if (current < target) return current + step;`
// IKOS intervals
// IKOS BREAKS src/rmp/behavior/behaviors.cpp: `    const float step = rate * delta;\n    if (current < target) return` -> `    float step;\n    if (current < target) return`
void prove_a_speed_never_passes_the_one_it_goes_to() {
    const float current = any<float>();
    const float target = any<float>();
    const float rate = any<float>();
    const float delta = any<float>();
    RMP_GIVEN(std::isfinite(current) && std::isfinite(target) && std::isfinite(rate) &&
              delta >= 0 && delta <= 1);
    const float at = approach(current, target, rate, delta);
    RMP_HOLDS(current <= target ? at >= current && at <= target
                                : at <= current && at >= target,
              "between the two");
}

// PROVES src/rmp/behavior/behaviors.cpp: eased
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors.cpp: `return 1 - (1 - t) * (1 - t);` -> `return 1 - (1 - t) * t;`
// IKOS intervals
// IKOS BREAKS src/rmp/behavior/behaviors.cpp: `return 1 - (1 - t) * (1 - t);` -> `{ float left; return 1 - left * left; }`
void prove_an_ease_begins_and_ends_where_it_should() {
    const auto kind = any<Ease>();
    RMP_HOLDS(eased(kind, 0) == 0 && eased(kind, 1) == 1, "0 at 0 and 1 at 1");
}

// PROVES src/rmp/behavior/behaviors.cpp: parallax_tiling
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/behavior/behaviors.cpp: `if (fit >= static_cast<float>(MAX_PARALLAX_COPIES - 1)) {` -> `if (fit >= 1e20f) {`
void prove_a_background_is_drawn_a_number_of_times_there_is() {
    const float shift = any<float>();
    RMP_GIVEN(
        !std::isfinite(shift)); // the remainder of any two floats is the C library's
    const ParallaxTiling tiles = parallax_tiling(shift, any<float>(), any<float>());
    RMP_HOLDS(tiles.copies >= 0 && tiles.copies <= MAX_PARALLAX_COPIES,
              "none, or as many as are allowed");
}
