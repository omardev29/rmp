// What the mixer is given of what a game asks for.
#include "prove.h"
#include "rmp/audio/audio.cpp"

// Whatever a game asks for, the mixer is given a volume, a pitch and a side it takes.
// PROVES src/rmp/audio/audio.cpp: clamp_volume, effect_volume
// BREAKS src/rmp/audio/audio.cpp: `    if (std::isnan(value)) return previous;` -> ``
// IKOS intervals
// IKOS BREAKS src/rmp/audio/audio.cpp: `if (std::isnan(value)) return previous;` -> `float kept; if (std::isnan(value)) return kept;`
void prove_a_volume_is_between_none_and_whole() {
    const float before = any<float>();
    RMP_GIVEN(before >= 0 && before <= 1);
    const float volume = rmp::audio::detail::clamp_volume(any<float>(), before);
    RMP_HOLDS(volume >= 0 && volume <= 1, "a volume");
    const float both = rmp::audio::detail::effect_volume(any<float>(), any<float>());
    RMP_HOLDS(both >= 0 && both <= 1, "an effect's volume times its bus's");
}

// PROVES src/rmp/audio/audio.cpp: raylib_pitch, raylib_pan
// BREAKS src/rmp/audio/audio.cpp: `if (!(pitch > 0) || !std::isfinite(pitch)) return 1.0f;` -> `if (pitch <= 0) return 1.0f;`
// BREAKS src/rmp/audio/audio.cpp: `    if (std::isnan(pan)) return 0.0f;` -> ``
void prove_a_pitch_and_a_side_are_ones_raylib_takes() {
    const float pitch = rmp::audio::detail::raylib_pitch(any<float>());
    RMP_HOLDS(pitch >= rmp::audio::detail::MIN_PITCH &&
                  pitch <= rmp::audio::detail::MAX_PITCH,
              "a pitch");
    const float pan = rmp::audio::detail::raylib_pan(any<float>());
    RMP_HOLDS(pan >= -1 && pan <= 1, "a side");
}
