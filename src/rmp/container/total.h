#pragma once
// ---------------------------------------------------------------------------
// What src/rmp asks of a FixedVector. Private to it.
//
// A FixedVector ends the program when it is asked for what it cannot do: one more in a full
// one, the last of an empty one. That is right for a mistake of a game's own, and no game may end
// for one of the framework's. So src/rmp calls nothing of it that can: it puts with
// try_push_back(), which says no, and takes and reads with these, which have an answer for every
// FixedVector there is. An empty one gives std::nullopt, and clang-tidy follows who reads that.
//
// clang-tidy refuses the others anywhere in src/rmp but here (custom-rmp-total), and here they
// are proved (tests/prove/total.cpp).
// ---------------------------------------------------------------------------

#include <rmp/container.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>

namespace rmp::detail {

// The one at `index`, if there is one.
template <class T, std::size_t N>
[[nodiscard]] std::optional<T> at_of(const container::FixedVector<T, N> &all,
                                     const std::size_t index) {
    if (index >= all.size()) return std::nullopt;
    return all[index];
}

// The last one, if there is one. It stays.
template <class T, std::size_t N>
[[nodiscard]] std::optional<T> last_of(const container::FixedVector<T, N> &all) {
    if (all.empty()) return std::nullopt;
    return all.back();
}

// The last one, if there is one, and it goes.
template <class T, std::size_t N>
std::optional<T> take_last(container::FixedVector<T, N> &all) {
    if (all.empty()) return std::nullopt;
    std::optional<T> last(std::move(all.back()));
    all.pop_back();
    return last;
}

// `change` is done to the last one. False, and it is not: there is none.
template <class T, std::size_t N, class Change>
bool with_last(container::FixedVector<T, N> &all, const Change &change) {
    if (all.empty()) return false;
    change(all.back());
    return true;
}

// The ones `gone` says go, and the others close up in the order they were in.
template <class T, std::size_t N, class Gone>
void drop_if(container::FixedVector<T, N> &all, const Gone &gone) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const T &one = all[i];
        if (gone(one)) continue;
        if (kept != i) all[kept] = std::move(all[i]);
        ++kept;
    }
    while (all.size() > kept) all.pop_back();
}

} // namespace rmp::detail
