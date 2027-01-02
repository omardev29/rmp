// src/rmp/container/total.h: what src/rmp asks of a FixedVector has an answer for every one there
// is, the empty and the full among them. And what each of them leaves behind.

#include "../src/rmp/container/total.h"

#include <rmp/container.h>

#include <doctest.h>

#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using rmp::container::FixedVector;
using rmp::detail::at_of;
using rmp::detail::drop_if;
using rmp::detail::last_of;
using rmp::detail::take_last;
using rmp::detail::with_last;

// 0, 1, 2... `count` of them.
template <class T, std::size_t N, class Make>
FixedVector<T, N> filled(const std::size_t count, const Make &make) {
    FixedVector<T, N> out;
    for (std::size_t i = 0; i < count; ++i) CHECK(out.try_push_back(make(i)));
    return out;
}

template <std::size_t N> FixedVector<int, N> numbers(const std::size_t count) {
    return filled<int, N>(count, [](const std::size_t i) { return static_cast<int>(i); });
}

template <std::size_t N> FixedVector<std::string, N> words(const std::size_t count) {
    return filled<std::string, N>(count, [](const std::size_t i) {
        return std::string(40, 'a') + std::to_string(i);
    });
}

// Counts the ones there are.
struct Alive {
    static inline int now = 0;
    int value = 0;
    explicit Alive(const int v) : value(v) { ++now; }
    Alive(const Alive &other) : value(other.value) { ++now; }
    Alive(Alive &&other) noexcept : value(std::exchange(other.value, -1)) { ++now; }
    Alive &operator=(const Alive &) = default;
    Alive &operator=(Alive &&other) noexcept {
        value = std::exchange(other.value, -1);
        return *this;
    }
    ~Alive() { --now; }
};

template <class T, std::size_t N> std::vector<T> as_list(const FixedVector<T, N> &all) {
    return std::vector<T>(all.begin(), all.end());
}

} // namespace

TEST_SUITE("container: total") {
    TEST_CASE("the one at a number, for every number and every size") {
        for (std::size_t size = 0; size <= 5; ++size) {
            CAPTURE(size);
            const FixedVector<int, 5> all = numbers<5>(size);
            for (std::size_t i = 0; i < 9; ++i) {
                CAPTURE(i);
                const std::optional<int> one = at_of(all, i);
                CHECK(one.has_value() == (i < size));
                CHECK(one.value_or(-1) == (i < size ? static_cast<int>(i) : -1));
            }
            // What -1 is, as a size: what an empty one's last used to be asked by.
            CHECK_FALSE(at_of(all, std::numeric_limits<std::size_t>::max()).has_value());
            CHECK(all.size() == size);
        }
    }

    TEST_CASE("the last one, and it stays") {
        for (std::size_t size = 0; size <= 4; ++size) {
            CAPTURE(size);
            const FixedVector<std::string, 4> all = words<4>(size);
            const std::optional<std::string> last = last_of(all);
            CHECK(last.has_value() == (size > 0));
            CHECK(all.size() == size);
            if (last) CHECK(*last == std::string(40, 'a') + std::to_string(size - 1));
            CHECK(as_list(all) == as_list(words<4>(size)));
        }
    }

    TEST_CASE("the last one taken, from a full one to an empty one and past it") {
        FixedVector<int, 4> all = numbers<4>(4);
        for (int expected = 3; expected >= 0; --expected) {
            CHECK(take_last(all).value_or(-1) == expected);
            CHECK(all.size() == static_cast<std::size_t>(expected));
        }
        for (int again = 0; again < 3; ++again) {
            CHECK_FALSE(take_last(all).has_value());
            CHECK(all.empty());
        }
        // And there is room again, all of it.
        for (int i = 0; i < 4; ++i) CHECK(all.try_push_back(i));
        CHECK_FALSE(all.try_push_back(4));
    }

    TEST_CASE("what is taken is moved, and not copied") {
        FixedVector<std::unique_ptr<int>, 3> all;
        CHECK(all.try_push_back(std::make_unique<int>(1)));
        CHECK(all.try_push_back(std::make_unique<int>(2)));
        const std::optional<std::unique_ptr<int>> last = take_last(all);
        REQUIRE(last.has_value());
        REQUIRE(*last != nullptr);
        CHECK(**last == 2);
        CHECK(all.size() == 1);
    }

    TEST_CASE("something done to the last one, and to no other") {
        FixedVector<int, 3> all;
        int asked = 0;
        const auto add_ten = [&asked](int &one) {
            ++asked;
            one += 10;
        };
        CHECK_FALSE(with_last(all, add_ten));
        CHECK(asked == 0);
        for (int size = 1; size <= 3; ++size) {
            CHECK(all.try_push_back(size));
            CHECK(with_last(all, add_ten));
            CHECK(asked == size);
        }
        CHECK(as_list(all) == std::vector<int>{ 11, 12, 13 });
    }

    TEST_CASE("the ones that go, whichever they are: every choice of every size") {
        for (std::size_t size = 0; size <= 6; ++size) {
            for (unsigned gone = 0; gone < (1U << size); ++gone) {
                CAPTURE(size);
                CAPTURE(gone);
                const auto goes = [gone](const int i) {
                    return ((gone >> static_cast<unsigned>(i)) & 1U) != 0;
                };
                FixedVector<int, 6> all = numbers<6>(size);
                drop_if(all, goes);
                std::vector<int> expected;
                for (int i = 0; i < static_cast<int>(size); ++i) {
                    if (!goes(i)) expected.push_back(i);
                }
                CHECK(as_list(all) == expected);
            }
        }
    }

    TEST_CASE("each is asked once, in order, and as it was") {
        FixedVector<int, 5> all = numbers<5>(5);
        std::vector<int> asked;
        drop_if(all, [&asked](const int one) {
            asked.push_back(one);
            return one % 2 == 0;
        });
        CHECK(asked == std::vector<int>{ 0, 1, 2, 3, 4 });
        CHECK(as_list(all) == std::vector<int>{ 1, 3 });
    }

    TEST_CASE("what goes is ended once, and what stays is not") {
        {
            FixedVector<Alive, 4> all;
            for (int i = 0; i < 4; ++i) CHECK(all.try_push_back(Alive(i)));
            CHECK(Alive::now == 4);
            drop_if(all, [](const Alive &one) { return one.value == 1; });
            CHECK(Alive::now == 3);
            CHECK(all.size() == 3);
            {
                const std::optional<Alive> last = take_last(all);
                REQUIRE(last.has_value());
                CHECK(last->value == 3);
                CHECK(Alive::now == 3);
            }
            CHECK(Alive::now == 2);
            drop_if(all, [](const Alive &) { return true; });
            CHECK(Alive::now == 0);
            CHECK(all.empty());
        }
        CHECK(Alive::now == 0);
    }

    TEST_CASE("one that cannot be copied closes up too") {
        FixedVector<std::unique_ptr<int>, 4> all;
        for (int i = 0; i < 4; ++i) CHECK(all.try_push_back(std::make_unique<int>(i)));
        drop_if(all, [](const std::unique_ptr<int> &one) { return *one < 2; });
        REQUIRE(all.size() == 2);
        int next = 2;
        for (const std::unique_ptr<int> &one : all) CHECK(*one == next++);
    }

    TEST_CASE("one with room for one") {
        FixedVector<int, 1> all;
        CHECK_FALSE(last_of(all).has_value());
        CHECK(all.try_push_back(7));
        CHECK_FALSE(all.try_push_back(8));
        CHECK(last_of(all).value_or(0) == 7);
        CHECK(with_last(all, [](int &one) { one = 9; }));
        CHECK(at_of(all, 0).value_or(0) == 9);
        drop_if(all, [](const int) { return false; });
        CHECK(all.full());
        CHECK(take_last(all).value_or(0) == 9);
        CHECK(all.empty());
    }
}
