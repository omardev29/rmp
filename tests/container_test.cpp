// ===========================================================================
// rmp::container: what a game sees of a FixedVector and of a FixedString, and how
// one that is full, or asked for what it has not, ends the program. That what is in
// them is right whatever the order of the calls is proved (tests/prove/container.cpp)
// and compared with the standard's (tests/property/container_prop.cpp).
// ===========================================================================

#include <doctest.h>

#include <rmp/container.h>
#include <rmp/text.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <csignal>
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>
#endif

using rmp::container::FixedString;
using rmp::container::FixedVector;

// Copied as bytes when what is in it is, and no larger than its room and a count.
static_assert(std::is_trivially_copyable_v<FixedVector<int, 4>>);
static_assert(std::is_trivially_destructible_v<FixedVector<int, 4>>);
static_assert(!std::is_trivially_copyable_v<FixedVector<std::string, 4>>);
static_assert(sizeof(FixedVector<int, 8>) == 8 * sizeof(int) + sizeof(std::size_t));
static_assert(std::is_trivially_copyable_v<FixedString<15>>);
static_assert(FixedString<8>("Play").view() == "Play");
static_assert(FixedString<4>("Play").size() == 4);
static_assert(std::is_nothrow_move_constructible_v<FixedVector<std::unique_ptr<int>, 2>>);
// A global one is made before any code runs.
static constinit FixedVector<int, 4> global_numbers;

namespace {

struct Point {
    int x = 0;
    int y = 0;
};

} // namespace

TEST_SUITE("container") {
    TEST_CASE("a FixedVector is filled, read, and emptied") {
        FixedVector<int, 3> v;
        CHECK(v.empty());
        CHECK(FixedVector<int, 3>::capacity() == 3);
        v.push_back(1);
        v.emplace_back(2) += 10;
        CHECK(v.try_push_back(3));
        CHECK(v.full());
        CHECK_FALSE(v.try_push_back(4));
        const int four = 4;
        CHECK_FALSE(v.try_push_back(four));
        CHECK(v == FixedVector<int, 3>{ 1, 12, 3 });
        CHECK(v.front() == 1);
        CHECK(v.back() == 3);
        v.pop_back();
        v.insert(0, 7);
        CHECK(v == FixedVector<int, 3>{ 7, 1, 12 });
        v.erase(1);
        CHECK(v == FixedVector<int, 3>{ 7, 12 });
        CHECK_FALSE(v == FixedVector<int, 3>{ 7, 13 });
        CHECK_FALSE(v == FixedVector<int, 3>{ 7 });
        v.resize(3);
        CHECK(v[2] == 0);
        v.resize(1);
        CHECK(v.size() == 1);
        v.clear();
        CHECK(v.empty());
        CHECK(global_numbers.empty());
    }

    TEST_CASE("a FixedVector is read by a loop, an algorithm and a span") {
        FixedVector<int, 8> v{ 3, 1, 2 };
        std::ranges::sort(v);
        int sum = 0;
        for (const int one : std::as_const(v)) sum = sum * 10 + one;
        CHECK(sum == 123);
        for (int &one : v) ++one;
        const std::span<const int> all = std::as_const(v).items();
        CHECK(all.size() == 3);
        CHECK(all[0] == 2);
        CHECK(std::ranges::find(v, 4) != v.end());
        CHECK(std::ranges::find(v, 9) == v.end());
        CHECK(std::as_const(v).front() == 2);
        CHECK(std::as_const(v).back() == 4);
        const FixedVector<int, 8> none;
        CHECK(none.begin() == none.end());
    }

    TEST_CASE("a FixedVector ends what is in it, and only once") {
        const auto counted = std::make_shared<int>(0);
        {
            FixedVector<std::shared_ptr<int>, 4> v;
            for (int i = 0; i < 4; ++i) v.push_back(counted);
            CHECK(counted.use_count() == 5);
            v.erase(0);
            CHECK(counted.use_count() == 4);
            FixedVector<std::shared_ptr<int>, 4> copy = v;
            CHECK(counted.use_count() == 7);
            const FixedVector<std::shared_ptr<int>, 4> moved = std::move(copy);
            CHECK(counted.use_count() == 7);
            CHECK(moved.size() == 3);
            v = moved;
            CHECK(counted.use_count() == 7);
            const auto &same = v;
            v = same;
            CHECK(counted.use_count() == 7);
            v.resize(1);
            CHECK(counted.use_count() == 5);
            v.clear();
            CHECK(counted.use_count() == 4);
        }
        CHECK(counted.use_count() == 1);
    }

    TEST_CASE("a FixedVector holds what cannot be copied, and what has no default") {
        FixedVector<std::unique_ptr<int>, 2> owners;
        owners.push_back(std::make_unique<int>(5));
        CHECK(owners.try_push_back(std::make_unique<int>(6)));
        FixedVector<std::unique_ptr<int>, 2> taken = std::move(owners);
        CHECK(*taken[1] == 6);
        taken.erase(0);
        CHECK(*taken.front() == 6);
        int one = 1;
        FixedVector<std::reference_wrapper<int>, 2> refs;
        refs.push_back(one);
        refs[0].get() = 2;
        CHECK(one == 2);
        FixedVector<Point, 2> points;
        points.push_back({ .x = 1, .y = 2 });
        CHECK(points[0].y == 2);
    }

    TEST_CASE("a FixedString holds a text whole, or says it does not fit") {
        FixedString<8> name = "Goddess";
        CHECK(name == "Goddess");
        CHECK(name.size() == 7);
        CHECK(name.try_append("!"));
        CHECK_FALSE(name.try_append("?"));
        CHECK(name == "Goddess!");
        CHECK_FALSE(name.try_assign("somebody"
                                    "else"));
        CHECK(name == "Goddess!");
        CHECK(name.try_assign("Omega"));
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): it ends in a NUL
        CHECK(std::string(name.view().data()) == "Omega");
        CHECK(name == FixedString<8>("Omega"));
        CHECK(FixedString<8>("Alpha") < name);
        name.clear();
        CHECK(name.empty());
        CHECK(FixedString<8>::capacity() == 8);
        // A text for whatever takes one.
        const FixedString<8> shown = "Score";
        CHECK(rmp::Text(shown).key() == "Score");
    }

    TEST_CASE("a FixedString is cut between two letters, when it is asked to") {
        FixedString<5> text;
        CHECK_FALSE(text.append_cut("caf\xC3\xA9s"));
        CHECK(text == "caf\xC3\xA9");
        CHECK_FALSE(text.assign_cut("cafe\xC3\xA9"));
        CHECK(text == "cafe");
        CHECK_FALSE(text.append_cut("\xE2\x82\xAC"));
        CHECK(text == "cafe");
        CHECK(text.assign_cut("\xF0\x9F\x98\x80"));
        CHECK_FALSE(FixedString<3>::cut("\xF0\x9F\x98\x80") == "\xF0\x9F\x98\x80");
        CHECK(FixedString<3>::cut("\xF0\x9F\x98\x80").empty());
        // Bytes that are no UTF-8 are cut where the room ends.
        CHECK(FixedString<5>::cut(std::string(9, '\x80')).size() == 5);
        CHECK(FixedString<2>::cut(std::string(9, '\x80')).size() == 2);
        // A piece of itself.
        text = "abcd";
        CHECK(text.assign_cut(text.view().substr(2)));
        CHECK(text == "cd");
        CHECK(text.append_cut(text));
        CHECK(text == "cdcd");
    }

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    TEST_CASE("one too many, or one that is not there, ends the program") {
        FixedVector<int, 2> full{ 1, 2 };
        FixedVector<int, 2> none;
        const std::initializer_list<std::function<void()>> mistakes = {
            [&] { full.push_back(3); },  [&] { full.emplace_back(3); },
            [&] { full.insert(0, 3); },  [&] { full.resize(3); },
            [&] { full[2] = 0; },        [&] { (void)std::as_const(full)[2]; },
            [&] { full.erase(2); },      [&] { none.pop_back(); },
            [&] { (void)none.front(); }, [&] { (void)none.back(); },
            [&] { none.insert(1, 3); },  [&] { (void)FixedVector<int, 1>{ 1, 2 }; },
        };
        for (const auto &mistake : mistakes) {
            const pid_t child = fork();
            REQUIRE(child >= 0);
            if (child == 0) {
                (void)std::signal(SIGABRT, SIG_DFL);
                mistake();
                _exit(0);
            }
            int status = 0;
            REQUIRE(waitpid(child, &status, 0) == child);
            CHECK(WIFSIGNALED(status));
            CHECK(WTERMSIG(status) == SIGABRT);
        }
    }
#endif
}
