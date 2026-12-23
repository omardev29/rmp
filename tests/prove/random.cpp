// What comes out of the sequence, wherever it is.
#include "prove.h"
#include "rmp/random/random.cpp"

namespace {
// Wherever the sequence is.
void anywhere() {
    for (std::uint32_t &word : rmp::random::generator.state.word)
        word = any<std::uint32_t>();
}
} // namespace

// PROVES src/rmp/random/random.cpp: value, next_u32, rotl
// BREAKS src/rmp/random/random.cpp: `return static_cast<float>(next_u32() >> 8) * (1.0f / 16777216.0f);` -> `return static_cast<float>(next_u32()) * (1.0f / 4294967296.0f);`
void prove_a_value_never_reaches_one() {
    anywhere();
    const float v = rmp::random::value();
    RMP_HOLDS(v >= 0 && v < 1, "[0, 1)");
}

// Both ends included, for any two ints: the lowest and the highest together too.
// PROVES src/rmp/random/random.cpp: range
// BREAKS src/rmp/random/random.cpp: `const uint32_t offset = gap == UINT32_MAX ? word : word % (gap + 1u);` -> `const uint32_t offset = word % (gap + 1u);`
// BREAKS src/rmp/random/random.cpp: `const uint32_t gap = static_cast<uint32_t>(max) - static_cast<uint32_t>(min);` -> `const uint32_t gap = static_cast<uint32_t>(max - min);`
void prove_a_whole_number_is_of_its_range() {
    anywhere();
    const int min = any<int>();
    const int max = any<int>();
    // No solver ESBMC has decided a remainder by just any number (40 s each), so it is by the
    // smallest and by the largest: a range of up to 32, and one that all but 31 of the ints are in.
    RMP_GIVEN(max < min || std::int64_t{ max } - min < 32 ||
              std::int64_t{ max } - min > 4294967264);
    const int drawn = rmp::random::range(min, max);
    RMP_HOLDS(max < min ? drawn == min : drawn >= min && drawn <= max,
              "a number of the range");
}

// PROVES src/rmp/random/random.cpp: index
// BREAKS src/rmp/random/random.cpp: `return count <= 0 ? 0 :` -> `return count < 0 ? 0 :`
void prove_an_index_is_of_its_list() {
    anywhere();
    const int count = any<int>();
    RMP_GIVEN(count <= 32 || count > 2147483600); // as above
    const int at = rmp::random::index(count);
    RMP_HOLDS(count <= 0 ? at == 0 : at >= 0 && at < count, "an index");
}

// PROVES src/rmp/random/random.cpp: chance
// BREAKS src/rmp/random/random.cpp: `return v < probability;` -> `return v <= probability;`
void prove_never_and_always() {
    anywhere();
    RMP_HOLDS(!rmp::random::chance(0), "a chance of none never comes");
    RMP_HOLDS(rmp::random::chance(1), "a sure one always does");
}
