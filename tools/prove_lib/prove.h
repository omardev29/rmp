// What a proof is written with. A proof is a function called prove_something() in a file of
// tests/prove/, with the source it is about included above it, so that what is proved is the code
// that ships and not a copy of it. `rmp analyze esbmc` in a game, and `rmp test prove` in the
// framework, run each one with ESBMC, on 64 and on 32 bits.
//
//     void prove_a_page_is_never_past_the_last() {
//         const int pages = any<int>();          // every int there is
//         RMP_GIVEN(pages > 0);                      // that the caller promises
//         const int page = clamp_page(any<int>(), pages);
//         RMP_HOLDS(page >= 0 && page < pages, "a page of the book");
//     }
//
// Beside what it says itself, every proof is of all of these, in every line it reaches: no index
// past the end, no null or freed pointer followed, no signed overflow, no division by zero, no shift
// past a type's width, and no loop that goes round more often than the proof allows for.
#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

extern "C" {
bool nondet_bool();
char nondet_char();
unsigned char nondet_uchar();
short nondet_short();
unsigned short nondet_ushort();
int nondet_int();
unsigned nondet_uint();
long long nondet_longlong();
unsigned long long nondet_ulonglong();
float nondet_float();
double nondet_double();
// ESBMC's own. It knows them; an editor does not.
void __ESBMC_assume(bool);
void __ESBMC_assert(bool, const char *);
}

// Every value a type has: for a float, the infinities, the NaNs and the denormals too.
template <class T> T any() {
    if constexpr (std::is_same_v<T, bool>) {
        return nondet_bool();
    } else if constexpr (std::is_same_v<T, float>) {
        return nondet_float();
    } else if constexpr (std::is_same_v<T, double>) {
        return nondet_double();
    } else if constexpr (std::is_enum_v<T>) {
        return static_cast<T>(any<std::underlying_type_t<T>>());
    } else if constexpr (std::is_unsigned_v<T>) {
        if constexpr (sizeof(T) == 1) return static_cast<T>(nondet_uchar());
        if constexpr (sizeof(T) == 2) return static_cast<T>(nondet_ushort());
        if constexpr (sizeof(T) == 4) return static_cast<T>(nondet_uint());
        if constexpr (sizeof(T) == 8) return static_cast<T>(nondet_ulonglong());
    } else {
        if constexpr (sizeof(T) == 1) return static_cast<T>(nondet_char());
        if constexpr (sizeof(T) == 2) return static_cast<T>(nondet_short());
        if constexpr (sizeof(T) == 4) return static_cast<T>(nondet_int());
        if constexpr (sizeof(T) == 8) return static_cast<T>(nondet_longlong());
    }
}

// What has to be true of the input for the question to make sense. A RMP_GIVEN() that nothing meets makes
// everything provable: the BREAKS lines of a proof are what shows that this one does not.
#define RMP_GIVEN(condition) __ESBMC_assume(condition)
#define RMP_HOLDS(condition, what) __ESBMC_assert(condition, what)

// Bytes that say anything, which is what ESBMC takes memory that nobody wrote for.
inline void any_bytes(void *, std::size_t) {}
template <class T, std::size_t N> void any_bytes(T (&bytes)[N]) { any_bytes(bytes, sizeof bytes); }

// A whole number of the range, its ends included.
template <class T> T any_of(T lowest, T highest) {
    const T value = any<T>();
    RMP_GIVEN(value >= lowest && value <= highest);
    return value;
}
