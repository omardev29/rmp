// The part of the C++ standard library the framework uses, written for ESBMC.
//
// A proof is only as good as the library under it, and only as fast. ESBMC brings models of its
// own, whose strings and vectors keep their elements in memory of their own: a vector of four
// structs with a name each was not decided in a minute. Here a container's elements are INSIDE it,
// in an array of a fixed size, so copying one is a plain assignment to the solver, and the same
// program takes three seconds. Every index, front(), back() and iterator range is asked for, as the
// hardened library of a Debug build does.
//
// What that costs, and why it is still a proof:
//
//   the size   a container that outgrows its array FAILS the proof, naming the macro to raise
//              (RMP_STD_TEXT, RMP_STD_ITEMS). Nothing is assumed away.
//   moving     a container that was moved from keeps what it held. The standard promises nothing
//              about it, so a proof cannot lean on it being empty.
//   addresses  an element never moves when its vector grows. A pointer kept across a push_back() is
//              AddressSanitizer's to find, in the tests.
//
// tests/prove_std_test.cpp runs all of it natively beside the real library, the same random calls on
// both. That is what RMP_STD is for: the namespace this is written into, `std` for ESBMC.
#pragma once

#ifndef RMP_STD
#define RMP_STD std
#define RMP_STD_IS_STD
#endif

// Characters in a string, and elements in any other container.
#ifndef RMP_STD_TEXT
#define RMP_STD_TEXT 16
#endif
#ifndef RMP_STD_ITEMS
#define RMP_STD_ITEMS 8
#endif

#include <cstddef>
#include <cstdint>
#include <compare>
#include <initializer_list>
#include <type_traits>
#include <utility>

// What the caller owes. Behind the ?: so that a call that owes nothing is a constant expression.
// To IKOS nothing goes on after a refusal: what came after was no index, and would be told again.
#ifndef RMP_STD_REFUSE
#ifdef __IKOS__
#define RMP_STD_REFUSE(what) (__ikos_assert(0), __builtin_unreachable())
#else
#define RMP_STD_REFUSE(what) __ESBMC_assert(false, what)
#endif
#endif
#define RMP_STD_NEEDS(condition, what) ((condition) ? (void)0 : RMP_STD_REFUSE(what))
#define RMP_STD_ROOM(condition, macro) \
    RMP_STD_NEEDS(condition, "the model is too small for this proof: raise " macro)

namespace RMP_STD::rmp_model {

// Anything with a begin() and an end(), a C array included.
template <class R> constexpr auto first_of(R &r) {
    if constexpr (std::is_array_v<R>) {
        return &r[0];
    } else {
        return r.begin();
    }
}
template <class R> constexpr auto last_of(R &r) {
    if constexpr (std::is_array_v<R>) {
        return &r[0] + std::extent_v<R>;
    } else {
        return r.end();
    }
}

// A value and nothing else, so that a template's argument is not deduced from it.
template <class T> struct given {
    using type = T;
};
template <class T> using given_t = typename given<T>::type;

} // namespace RMP_STD::rmp_model

#ifdef __IKOS__
// The free functions over a container, which ESBMC has in its own <array> and IKOS nowhere: it
// reads what clang compiles, and <iterator> is a header of the machine's.
namespace RMP_STD {
template <class C> constexpr auto data(C &c) -> decltype(c.data()) { return c.data(); }
template <class C> constexpr auto size(const C &c) -> decltype(c.size()) {
    return c.size();
}
template <class T, std::size_t N> constexpr T *data(T (&a)[N]) { return a; }
template <class T, std::size_t N> constexpr std::size_t size(const T (&)[N]) { return N; }
template <class T, std::size_t N> constexpr std::ptrdiff_t ssize(const T (&)[N]) {
    return N;
}
template <class It> constexpr It next(It at, std::ptrdiff_t n = 1) { return at + n; }
template <class It> constexpr It prev(It at, std::ptrdiff_t n = 1) { return at - n; }
} // namespace RMP_STD
#endif
