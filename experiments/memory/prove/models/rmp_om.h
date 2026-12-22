// What the framework's headers name and ESBMC 8.9's models of the library do not have.
#pragma once
#include <memory>
#include <utility>
#include <algorithm>
#include <functional>
#include <array>
namespace std {
template <class T, class... A> constexpr T *construct_at(T *p, A &&...a) { return ::new (static_cast<void *>(p)) T(static_cast<A &&>(a)...); }
template <class T> constexpr void destroy_at(T *p) { p->~T(); }
template <class T, class U> constexpr bool cmp_less(T a, U b) { return a < 0 && !(b < 0) ? true : (b < 0 && !(a < 0) ? false : static_cast<long long>(a) < static_cast<long long>(b)); }
template <class T, class U> constexpr bool cmp_greater_equal(T a, U b) { return !cmp_less(a, b); }
template <class T, class U> constexpr bool cmp_greater(T a, U b) { return cmp_less(b, a); }
template <class T, class U> constexpr bool cmp_less_equal(T a, U b) { return !cmp_less(b, a); }

template <class T, class... U> array(T, U...) -> array<T, 1 + sizeof...(U)>;
template <class It, class N, class Out> constexpr Out copy_n(It from, N n, Out to) { for (; n > 0; --n) *to++ = *from++; return to; }
constexpr float lerp(float a, float b, float t) { return a + t * (b - a); }
namespace ranges {
template <class R> constexpr auto begin(R &r) { return r.begin(); }
template <class R> constexpr auto end(R &r) { return r.end(); }
template <class R, class P> constexpr auto find_if(R &&r, P p) { auto it = r.begin(); for (; it != r.end(); ++it) if (p(*it)) break; return it; }
template <class R, class V> constexpr auto find(R &&r, const V &v) { auto it = r.begin(); for (; it != r.end(); ++it) if (*it == v) break; return it; }
template <class R, class P> constexpr bool any_of(R &&r, P p) { for (auto &&x : r) if (p(x)) return true; return false; }
template <class R, class P> constexpr bool all_of(R &&r, P p) { for (auto &&x : r) if (!p(x)) return false; return true; }
template <class R, class P> constexpr bool none_of(R &&r, P p) { return !any_of(r, p); }
template <class R, class V> constexpr bool contains(R &&r, const V &v) { for (auto &&x : r) if (x == v) return true; return false; }
template <class R, class V> constexpr auto count(R &&r, const V &v) { long n = 0; for (auto &&x : r) if (x == v) ++n; return n; }
template <class R, class P> constexpr auto count_if(R &&r, P p) { long n = 0; for (auto &&x : r) if (p(x)) ++n; return n; }
template <class R, class V> constexpr void fill(R &&r, const V &v) { for (auto &&x : r) x = v; }
template <class R, class O> constexpr O copy(R &&r, O o) { for (auto &&x : r) *o++ = x; return o; }
template <class R> constexpr void sort(R &&r) { std::sort(r.begin(), r.end()); }
template <class R, class C> constexpr void sort(R &&r, C c) { std::sort(r.begin(), r.end(), c); }
template <class R> constexpr void reverse(R &&r) { std::reverse(r.begin(), r.end()); }
} // namespace ranges
} // namespace std
