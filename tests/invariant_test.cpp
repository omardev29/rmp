// src/rmp/invariant.h: a promise of the framework's that is broken says so and stops
// a Debug build, and is not there in a release. And some of the promises themselves, broken on
// purpose from outside, which is what a mistake in src/rmp would look like.

#include "../src/rmp/assets/slots.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/invariant.h"
#include "../src/rmp/ui/recycled.h"

#include <doctest/doctest.h>
#include <raylib.h>

#include <array>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace {

struct {
    int broken = 0;
    std::vector<std::string> said;
} heard;

// RMP_PRINTF_FORMAT is for a function of ours; raylib declares this one's type.
// NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's signature, not ours to choose
void hear(int level, const char *text, va_list args) {
    std::array<char, 1024> line{};
    std::vsnprintf(line.data(), line.size(), text, args);
    if (level == LOG_ERROR) heard.said.emplace_back(line.data());
}

// A handler that counts, and raylib's log in a list, until it goes.
class Counting {
public:
    Counting() : _before(rmp::detail::set_invariant_handler([] { ++heard.broken; })) {
        heard.broken = 0;
        heard.said.clear();
        SetTraceLogCallback(hear);
    }
    Counting(const Counting &) = delete;
    Counting &operator=(const Counting &) = delete;
    Counting(Counting &&) = delete;
    Counting &operator=(Counting &&) = delete;
    ~Counting() {
        SetTraceLogCallback(nullptr);
        rmp::detail::set_invariant_handler(_before);
    }

private:
    rmp::detail::InvariantHandler _before;
};

} // namespace

TEST_SUITE("invariant") {
    TEST_CASE("one that holds says nothing") {
        const Counting counting;
        RMP_INVARIANT(1 + 1 == 2, "arithmetic");
        CHECK(heard.broken == 0);
        CHECK(heard.said.empty());
    }

    TEST_CASE("the condition is read once in a Debug build, and never in a release") {
        const Counting counting;
        int asked = 0;
        const auto ask = [&asked] {
            ++asked;
            return true;
        };
        RMP_INVARIANT(ask(), "it is asked");
        static_cast<void>(ask); // a release reads no more than its type
        CHECK(asked == (RMP_INVARIANTS != 0 ? 1 : 0));
        CHECK(heard.broken == 0);
    }

    TEST_CASE("what a broken one says, and what it ends with") {
        const Counting counting;
        rmp::detail::invariant_failed("somewhere.cpp", 7, "a thing that holds");
        CHECK(heard.broken == 1);
        REQUIRE(heard.said.size() == 1);
        CHECK(heard.said[0].find("somewhere.cpp:7") != std::string::npos);
        CHECK(heard.said[0].find("\"a thing that holds\"") != std::string::npos);
        CHECK(heard.said[0].find("not of your game") != std::string::npos);
    }

    TEST_CASE("the handler a test swapped is given back, and nothing puts abort() back") {
        const auto first = rmp::detail::set_invariant_handler([] {});
        const auto second = rmp::detail::set_invariant_handler(nullptr);
        CHECK(second != first);
        CHECK(rmp::detail::set_invariant_handler(first) != nullptr);
    }

#if RMP_INVARIANTS
    TEST_CASE("one that does not says which, where, and whose fault it is, every time") {
        const Counting counting;
        for (int i = 0; i < 2; ++i) RMP_INVARIANT(heard.broken < 0, "a thing that holds");
        CHECK(heard.broken == 2);
        REQUIRE(heard.said.size() == 2);
        CHECK(heard.said[0].find("invariant_test.cpp:") != std::string::npos);
        CHECK(heard.said[0].find("\"a thing that holds\"") != std::string::npos);
        CHECK(heard.said[0].find("not of your game") != std::string::npos);
    }

    TEST_CASE("it is one statement, wherever a statement goes") {
        const Counting counting;
        // NOLINTNEXTLINE(readability-braces-around-statements): what it is about
        if (heard.broken == 0)
            RMP_INVARIANT(false, "the if's");
        else
            RMP_INVARIANT(false, "the else's");
        CHECK(heard.broken == 1);
        CHECK(heard.said[0].find("the if's") != std::string::npos);
    }

    TEST_CASE("a place nothing was put in is not read: Slots") {
        rmp::detail::Slots<int> slots;
        const rmp::detail::SlotKey key = slots.take();
        slots.at(key.index) = 7;
        static_cast<void>(slots.drop(key.index));
        const Counting counting;
        static_cast<void>(slots.at(key.index));
        CHECK(heard.broken == 1);
    }

    TEST_CASE("a record of last frame's is not read: Recycled") {
        rmp::ui::detail::Recycled<int> records;
        records.add() = 1;
        records.add() = 2;
        records.pop();
        const Counting counting;
        CHECK(records.at(0) == 1);
        CHECK(heard.broken == 0);
        static_cast<void>(records.at(1));
        CHECK(heard.broken == 1);
    }

    TEST_CASE("a letter is not taken off a text with none") {
        std::string_view none;
        const Counting counting;
        rmp::detail::take_codepoint(none);
        CHECK(heard.broken == 1);
    }
#endif
}
