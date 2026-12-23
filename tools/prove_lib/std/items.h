#pragma once
#include "base.h"

namespace RMP_STD {

namespace rmp_model {

// Where a vector's elements are: inside it -- or, for a type that holds a vector of itself (a save's
// Value), whose size is not known yet where the vector is written, in a block of their own.
//
// ESBMC copies a whole array only when its elements are plain; any other is copied one by one.
template <class T, bool Empty> struct Inside {
    T v[RMP_STD_ITEMS]{};

    constexpr Inside() = default;
    constexpr Inside(const Inside &) = default;
    constexpr Inside &operator=(const Inside &) = default;
    constexpr Inside(const Inside &other)
        requires(!std::is_trivially_copyable_v<T>)
    {
        *this = other;
    }
    constexpr Inside &operator=(const Inside &other)
        requires(!std::is_trivially_copyable_v<T> && std::is_copy_assignable_v<T>)
    {
        for (std::size_t i = 0; i < RMP_STD_ITEMS; ++i) v[i] = other.v[i];
        return *this;
    }
    constexpr Inside(Inside &&other) noexcept
        requires(!std::is_trivially_copyable_v<T>)
    {
        *this = std::move(other);
    }
    constexpr Inside &operator=(Inside &&other) noexcept
        requires(!std::is_trivially_copyable_v<T>)
    {
        for (std::size_t i = 0; i < RMP_STD_ITEMS; ++i) v[i] = std::move(other.v[i]);
        return *this;
    }
};
// There is no empty one to begin with: the places are there and nothing is in them yet.
template <class T> struct Inside<T, false> {
    union {
        T v[RMP_STD_ITEMS];
    };
    constexpr Inside() {}
    constexpr Inside(const Inside &other) { *this = other; }
    constexpr Inside &operator=(const Inside &other) {
        for (std::size_t i = 0; i < RMP_STD_ITEMS; ++i) v[i] = other.v[i];
        return *this;
    }
    constexpr ~Inside() {}
};
template <class T> struct Apart {
    T *v = nullptr;

    constexpr Apart() = default;
    constexpr Apart(const Apart &other) { *this = other; }
    constexpr Apart(Apart &&other) noexcept : v(other.v) { other.v = nullptr; }
    constexpr Apart &operator=(const Apart &other) {
        if (this == &other) return *this;
        if (other.v == nullptr) {
            delete[] v;
            v = nullptr;
            return *this;
        }
        room();
        for (std::size_t i = 0; i < RMP_STD_ITEMS; ++i) v[i] = other.v[i];
        return *this;
    }
    constexpr Apart &operator=(Apart &&other) noexcept {
        T *mine = v;
        v = other.v;
        other.v = mine;
        return *this;
    }
    constexpr ~Apart() { delete[] v; }
    constexpr void room() {
        if (v == nullptr) v = new T[RMP_STD_ITEMS];
    }
};

// Named only once T is whole: a question about a type is an error in the middle of it.
template <class T, bool Whole> struct Held {
    using type = Apart<T>;
};
template <class T> struct Held<T, true> {
    using type = Inside<T, std::is_default_constructible_v<T>>;
};

} // namespace rmp_model

} // namespace RMP_STD
