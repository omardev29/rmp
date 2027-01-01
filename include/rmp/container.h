#pragma once
// ---------------------------------------------------------------------------
// rmp::container — what the standard library does not have, and a game misses.
//
// Two containers whose room is inside them: they never ask for memory, so one
// can be filled in every frame. Both are on the stack, or inside the object that
// has them, and how much they hold is said when it compiles.
//
//     rmp::container::FixedVector<Vector2, 16> path;      // 16 at most
//     path.push_back({ 10, 20 });                         // one too many stops the game
//     if (!path.try_push_back(next)) drop(next);          // or says so, and nothing is put
//     for (const Vector2 &point : path) DrawCircleV(point, 2, RED);
//
//     rmp::container::FixedString<23> name = "Goddess";   // 23 bytes at most
//     if (!name.try_append(" II")) name.append_cut(" II"); // what fits, in whole letters
//
// For everything else there is std::vector and std::string: use these where a
// limit is known and small. A local one of more than a couple of KB is slower than
// a std::vector, for a release sets every local to zero first; more than 16 KB does
// not compile, for the web's stack is 64.
//
// What is in them is proved and not only tested: tests/prove/container.cpp.
// ---------------------------------------------------------------------------

#include <rmp/config.h>

#include <array>
#include <compare>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace rmp::container {

namespace detail {

// The program ends here, in a release too, and the log says which mistake it was: past
// its end there is somebody else's memory.
[[noreturn]] void stop_full(std::size_t room);
[[noreturn]] void stop_outside(std::size_t index, std::size_t size);

// How many bytes of `text` fit in `room` without cutting a UTF-8 letter in two.
[[nodiscard]] std::size_t whole_letters(std::string_view text, std::size_t room);

inline constexpr std::size_t MOST_BYTES = std::size_t{ 16 } * 1024;

// The room, with nothing made in it, and how much of it is used. Of a T whose copy is
// its bytes, the copy of this is its bytes.
template <class T, std::size_t N, bool PLAIN = std::is_trivially_copyable_v<T>>
struct Room {
    union Places {
        constexpr Places() noexcept : nothing{} {}
        // What is there before any is made: a union with none of its own is no constant to GCC,
        // and a global one would be made by code, after another file has used it.
        unsigned char nothing;
        std::array<T, N> all;
    };
    Places places;
    std::size_t used = 0;
};

// Of any other, each one is made, moved and ended by what T says.
template <class T, std::size_t N> struct Room<T, N, false> {
    union Places {
        constexpr Places() noexcept : nothing{} {}
        Places(const Places &) = delete;
        Places(Places &&) = delete;
        Places &operator=(const Places &) = delete;
        Places &operator=(Places &&) = delete;
        ~Places() {
        } // NOLINT(modernize-use-equals-default): what is in it is ended by end_from()
        unsigned char nothing;
        std::array<T, N> all;
    };
    Places places;
    std::size_t used = 0;

    constexpr Room() noexcept = default;
    Room(const Room &other) { take(other); }
    Room(Room &&other) noexcept { take(std::move(other)); }
    Room &operator=(const Room &other) {
        if (this == &other) return *this;
        end_from(0);
        take(other);
        return *this;
    }
    Room &operator=(Room &&other) noexcept {
        if (this == &other) return *this;
        end_from(0);
        take(std::move(other));
        return *this;
    }
    ~Room() { end_from(0); }

    void end_from(const std::size_t first) {
        while (used > first) {
            --used;
            std::destroy_at(std::addressof(places.all[used]));
        }
    }

private:
    void take(const Room &other) {
        for (; used < other.used; ++used)
            std::construct_at(std::addressof(places.all[used]), other.places.all[used]);
    }
    // What was moved from is left empty, as a std::vector is.
    void take(Room &&other) {
        for (; used < other.used; ++used)
            std::construct_at(std::addressof(places.all[used]),
                              std::move(other.places.all[used]));
        other.end_from(0);
    }
};

} // namespace detail

// Up to N of T, one after the other, with a std::vector's names. The room is inside, and
// costs nothing until something is put in it. Putting one more in a full one ends the
// program, in a release too; try_push_back() says so instead. So does [] outside of what is in it.
template <class T, std::size_t N> class FixedVector {
    static_assert(N > 0, "a FixedVector of nothing");
    static_assert(
        sizeof(T) * N <= detail::MOST_BYTES,
        "a FixedVector of more than 16 KB does not belong on the stack: std::vector");
    static constexpr bool PLAIN = std::is_trivially_copyable_v<T>;

public:
    using value_type = T; // NOLINT(readability-identifier-naming): the standard's name
    using size_type = std::size_t; // NOLINT(readability-identifier-naming): as above

    // Empty, or with these in it.
    constexpr FixedVector() noexcept = default;
    FixedVector(std::initializer_list<T> those) {
        for (const T &one : those) push_back(one);
    }

    // How many there are in it.
    [[nodiscard]] constexpr std::size_t size() const { return _room.used; }
    // Whether there is none.
    [[nodiscard]] constexpr bool empty() const { return _room.used == 0; }
    // Whether there is no room for one more.
    [[nodiscard]] constexpr bool full() const { return _room.used == N; }
    // How many fit: N.
    [[nodiscard]] static constexpr std::size_t capacity() { return N; }

    // One more, at the end.
    void push_back(const T &one) { emplace_back(one); }
    void push_back(T &&one) { emplace_back(std::move(one)); }
    // One more, made there of `parts`.
    template <class... Parts> T &emplace_back(Parts &&...parts) RMP_LIFETIMEBOUND {
        if (full()) [[unlikely]]
            detail::stop_full(N);
        return make(static_cast<Parts &&>(parts)...);
    }
    // One more, or false and nothing was put: it was full.
    [[nodiscard]] bool try_push_back(const T &one) {
        if (full()) return false;
        make(one);
        return true;
    }
    [[nodiscard]] bool try_push_back(T &&one) {
        if (full()) return false;
        make(std::move(one));
        return true;
    }

    // The one at `index`. One that is not there ends the program.
    [[nodiscard]] T &operator[](std::size_t index) RMP_LIFETIMEBOUND {
        if (index >= _room.used) [[unlikely]]
            detail::stop_outside(index, _room.used);
        return _room.places.all[index];
    }
    [[nodiscard]] const T &operator[](std::size_t index) const RMP_LIFETIMEBOUND {
        if (index >= _room.used) [[unlikely]]
            detail::stop_outside(index, _room.used);
        return _room.places.all[index];
    }
    // The first one. Of an empty one, it ends the program, and so does back().
    [[nodiscard]] T &front() RMP_LIFETIMEBOUND { return (*this)[0]; }
    [[nodiscard]] const T &front() const RMP_LIFETIMEBOUND { return (*this)[0]; }
    // The last one: of an empty one, size() - 1 is past any end.
    [[nodiscard]] T &back() RMP_LIFETIMEBOUND { return (*this)[_room.used - 1]; }
    [[nodiscard]] const T &back() const RMP_LIFETIMEBOUND {
        return (*this)[_room.used - 1];
    }

    // The last one goes. An empty one ends the program.
    void pop_back() {
        if (empty()) [[unlikely]]
            detail::stop_outside(0, 0);
        shrink(_room.used - 1);
    }
    void clear() { shrink(0); }
    // As many as `count`: the last ones go, or more are made, each a T{}.
    void resize(std::size_t count) {
        if (count < _room.used) shrink(count);
        while (_room.used < count) emplace_back();
    }
    // `one` at `index`, and what was there and after it one place on. At size(), the end.
    void insert(std::size_t index, T one) {
        if (index > _room.used) [[unlikely]]
            detail::stop_outside(index, _room.used);
        emplace_back(std::move(one));
        for (std::size_t i = _room.used - 1; i > index; --i)
            std::swap(_room.places.all[i], _room.places.all[i - 1]);
    }
    // The one at `index` goes, and those after it come one place back.
    void erase(std::size_t index) {
        if (index >= _room.used) [[unlikely]]
            detail::stop_outside(index, _room.used);
        for (std::size_t i = index; i + 1 < _room.used; ++i)
            _room.places.all[i] = std::move(_room.places.all[i + 1]);
        shrink(_room.used - 1);
    }

    // All of them, for a function that takes a std::span, and for a loop.
    // NOLINTNEXTLINE(clang-diagnostic-lifetime-safety-*): a span of a span of ours
    [[nodiscard]] std::span<T> items() RMP_LIFETIMEBOUND {
        return std::span<T>(_room.places.all).first(_room.used);
    }
    // The same, to read.
    // NOLINTNEXTLINE(clang-diagnostic-lifetime-safety-*): a span of a span of ours
    [[nodiscard]] std::span<const T> items() const RMP_LIFETIMEBOUND {
        return std::span<const T>(_room.places.all).first(_room.used);
    }
    // From the first one to past the last, for a loop and for the standard's algorithms.
    [[nodiscard]] auto begin() RMP_LIFETIMEBOUND { return items().begin(); }
    [[nodiscard]] auto end() RMP_LIFETIMEBOUND { return items().end(); }
    [[nodiscard]] auto begin() const RMP_LIFETIMEBOUND { return items().begin(); }
    [[nodiscard]] auto end() const RMP_LIFETIMEBOUND { return items().end(); }

    // As many, and each the same.
    [[nodiscard]] friend bool operator==(const FixedVector &a, const FixedVector &b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (!(a[i] == b[i])) return false;
        return true;
    }

private:
    template <class... Parts> T &make(Parts &&...parts) RMP_LIFETIMEBOUND {
        T &made = _room.places.all[_room.used];
        std::construct_at(std::addressof(made), static_cast<Parts &&>(parts)...);
        ++_room.used;
        return made;
    }
    void shrink(std::size_t count) {
        if constexpr (PLAIN)
            _room.used = count;
        else
            _room.end_from(count);
    }

    detail::Room<T, N> _room;
};

// Up to N bytes of text, always with a NUL after them, so view().data() is a C string too.
// A literal that does not fit does not compile. A text made at runtime is never cut without
// being asked to: try_*() put all of it or nothing, *_cut() what fits, and never half a letter.
template <std::size_t N> class FixedString {
    static_assert(N > 0, "a FixedString of nothing");
    static_assert(
        N < detail::MOST_BYTES,
        "a FixedString of more than 16 KB does not belong on the stack: std::string");

public:
    // Empty, or a literal: one that does not fit does not compile.
    constexpr FixedString() noexcept = default;
    template <std::size_t M>
    // NOLINTNEXTLINE(google-explicit-constructor,modernize-avoid-c-arrays): a literal is one
    constexpr FixedString(const char (&literal)[M]) {
        static_assert(M <= N + 1,
                      "this literal is longer than the FixedString it is for");
        for (const char c : literal) {
            if (c == '\0' || _size == N) break;
            _bytes[_size] = c;
            ++_size;
        }
    }
    // What fits of `text`, in whole letters.
    [[nodiscard]] static FixedString cut(std::string_view text) {
        FixedString out;
        (void)out.append_cut(text);
        return out;
    }

    // How many bytes it has: a letter may be more than one.
    [[nodiscard]] constexpr std::size_t size() const { return _size; }
    // Whether there is no text in it.
    [[nodiscard]] constexpr bool empty() const { return _size == 0; }
    // How many bytes fit: N.
    [[nodiscard]] static constexpr std::size_t capacity() { return N; }

    // The text, with a NUL after it. It points into this.
    // NOLINTNEXTLINE(clang-diagnostic-lifetime-safety-*): of the array in this
    [[nodiscard]] constexpr std::string_view view() const RMP_LIFETIMEBOUND {
        return std::string_view(_bytes.data(), _size);
    }
    // The same, for whatever takes a text.
    // NOLINTNEXTLINE(google-explicit-constructor): so that it is written as one
    constexpr operator std::string_view() const RMP_LIFETIMEBOUND { return view(); }

    // `text` in place of what there was, or after it. False, and nothing changed: it does not fit.
    [[nodiscard]] bool try_assign(std::string_view text) {
        if (text.size() > N) return false;
        put(0, text);
        return true;
    }
    [[nodiscard]] bool try_append(std::string_view text) {
        if (text.size() > N - _size) return false;
        put(_size, text);
        return true;
    }
    // The same, of what fits of it. False: some of it was left out.
    bool assign_cut(std::string_view text) {
        const std::size_t whole = detail::whole_letters(text, N);
        put(0, text.substr(0, whole));
        return whole == text.size();
    }
    bool append_cut(std::string_view text) {
        const std::size_t whole = detail::whole_letters(text, N - _size);
        put(_size, text.substr(0, whole));
        return whole == text.size();
    }
    void clear() { put(0, {}); }

    // The same bytes.
    [[nodiscard]] friend constexpr bool operator==(const FixedString &a,
                                                   const FixedString &b) {
        return a.view() == b.view();
    }
    [[nodiscard]] friend constexpr bool operator==(const FixedString &a,
                                                   std::string_view b) {
        return a.view() == b;
    }
    // NOLINTBEGIN(modernize-avoid-c-arrays): a literal is one
    // The same, of a literal.
    template <std::size_t M>
    [[nodiscard]] friend constexpr bool operator==(const FixedString &a,
                                                   const char (&b)[M]) {
        return a.view() == std::string_view(b);
    }
    // NOLINTEND(modernize-avoid-c-arrays)
    // In the order of their bytes.
    [[nodiscard]] friend constexpr auto operator<=>(const FixedString &a,
                                                    const FixedString &b) {
        return a.view() <=> b.view();
    }

private:
    // `text` may be a part of this same string: it is read before what it would be written over.
    void put(std::size_t at, std::string_view text) {
        for (std::size_t i = 0; i < text.size(); ++i) _bytes[at + i] = text[i];
        _size = at + text.size();
        _bytes[_size] = '\0';
    }

    std::array<char, N + 1> _bytes{};
    std::size_t _size = 0;
};

} // namespace rmp::container
