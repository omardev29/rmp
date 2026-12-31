// ===========================================================================
// rmp::utils: what a format gives, character for character, and where each of
// the three functions puts its line. The same formats go through std::format
// where the standard library has one -- the reference -- and
// tests/property/utils_prop.cpp does it with any number, any text and any format.
// ===========================================================================

#include <doctest.h>

#include "../src/rmp/internal.h"

#include <rmp/math.h>
#include <rmp/utils.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <climits>
#include <clocale>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#if __has_include(<format>) && !defined(__APPLE__)
#include <format>
#include <span>
#endif

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace game {

struct Enemy {
    std::string name;
    int hp = 0;
};
std::string to_string(const Enemy &e) {
    return rmp::utils::format("{} ({} hp)", e.name, e.hp);
}

enum class Door : std::uint8_t { OPEN, SHUT };
std::string to_string(const Door &door) { return door == Door::OPEN ? "open" : "shut"; }

} // namespace game

namespace {

namespace d = rmp::utils::detail;
namespace u = rmp::utils;

// What is wrong with a format nobody compiled, asked while the program runs.
template <class... A> std::string_view wrong(std::string_view text) {
    const std::array<d::Shape, sizeof...(A)> shapes{ d::shape_of<A>()... };
    return d::check(text, shapes);
}

template <class... A> std::string at_run_time(std::string_view text, const A &...args) {
    const std::array<d::Arg, sizeof...(A)> all{ d::arg_of(args)... };
    return d::filled(text, all);
}

#if defined(__cpp_lib_format) && !defined(__APPLE__)
template <class... A> void same(std::string_view text, const A &...args) {
    INFO("the format: " << text);
    CHECK(wrong<A...>(text).empty());
    CHECK(at_run_time(text, args...) ==
          std::vformat(text, std::make_format_args(args...)));
}
#endif

// The lines raylib was told to log, with their level.
struct Logged {
    std::vector<std::pair<int, std::string>> lines;
};
Logged logged;

struct Listening {
    Listening() {
        logged.lines.clear();
        // NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's TraceLogCallback, a C signature
        SetTraceLogCallback([](int level, const char *text, va_list args) {
            std::array<char, 1024> line{};
            std::vsnprintf(line.data(), line.size(), text, args);
            logged.lines.emplace_back(level, line.data());
        });
    }
    ~Listening() { SetTraceLogCallback(nullptr); }
    Listening(const Listening &) = delete;
    Listening &operator=(const Listening &) = delete;
};

#if !defined(_WIN32)
// What a program writes on stdout or stderr while this is alive.
class Caught {
public:
    // The number the system knows the stream by: 1 is stdout, 2 is stderr.
    explicit Caught(int stream) : _stream(stream), _file(std::tmpfile()) {
        REQUIRE(_file != nullptr);
        std::fflush(nullptr);
        _before = dup(_stream);
        dup2(fileno(_file.get()), _stream);
    }
    ~Caught() { stop(); }
    Caught(const Caught &) = delete;
    Caught &operator=(const Caught &) = delete;

    std::string text() {
        stop();
        REQUIRE(std::fseek(_file.get(), 0, SEEK_SET) == 0);
        std::array<char, 4096> all{};
        const std::size_t size = std::fread(all.data(), 1, all.size(), _file.get());
        REQUIRE(size < all.size());
        return { all.data(), size };
    }

private:
    void stop() {
        if (_before < 0) return;
        std::fflush(nullptr);
        dup2(_before, _stream);
        close(_before);
        _before = -1;
    }
    struct Close {
        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,custom-rmp-raw-pointer): a deleter
        void operator()(std::FILE *file) const { (void)std::fclose(file); }
    };
    int _stream;
    std::unique_ptr<std::FILE, Close> _file;
    int _before = -1;
};
#endif

} // namespace

TEST_SUITE("utils") {
    TEST_CASE("braces take the arguments in order, or by number") {
        CHECK(u::format("no braces") == "no braces");
        CHECK(u::format("") == "");
        CHECK(u::format("{} and {}", 1, "two") == "1 and two");
        CHECK(u::format("{1} and {0}, {1}", 1, "two") == "two and 1, two");
        CHECK(u::format("{{}} {{{}}}", 3) == "{} {3}");
        CHECK(u::format("one is left over: {}", 1, 2) == "one is left over: 1");
    }

    TEST_CASE("whole numbers of every size, to both ends") {
        CHECK(u::format("{} {}", INT_MIN, INT_MAX) == "-2147483648 2147483647");
        CHECK(u::format("{} {}", INT64_MIN, UINT64_MAX) ==
              "-9223372036854775808 18446744073709551615");
        CHECK(u::format("{} {}", INT64_MAX, INT64_MIN + 1) ==
              "9223372036854775807 -9223372036854775807");
        CHECK(u::format("{}", std::uint8_t{ 200 }) == "200"); // a number, never a letter
        CHECK(u::format("{}", std::int8_t{ -5 }) == "-5");
        CHECK(u::format("{:x} {:X} {:#x} {:#X} {:o} {:#o} {:b} {:#b} {:#B}", 255, 255,
                        255, 255, 8, 8, 5, 5,
                        5) == "ff FF 0xff 0XFF 10 010 101 0b101 0B101");
        CHECK(u::format("{:#o} {:#x} {:x}", 0, 0, -255) == "0 0x0 -ff");
        CHECK(u::format("[{:5}] [{:<5}] [{:^5}] [{:*>5}] [{:05}]", 42, 42, 42, 42, -42) ==
              "[   42] [42   ] [ 42  ] [***42] [-0042]");
        CHECK(u::format("{:+} {: } {:-} {:+}", 1, 1, 1, -1) == "+1  1 1 -1");
        CHECK(u::format("{:#06x} {:<06}|", 255, 7) ==
              "0x00ff 7     |"); // aligned: no zeros
        CHECK(u::format("{:c}", 65) == "A");
        CHECK(u::format("[{:c}] [{:3c}] [{:c}]", 256, 1000, -129) ==
              "[] [   ] []"); // none is a char
        CHECK(u::format("{:c}{:c}", 255, -1) == "\xFF\xFF");
    }

    TEST_CASE("numbers with decimals: the fewest digits that read back") {
        CHECK(u::format("{} {} {} {}", 0.1, 0.1F, 3.0F, -2.5) == "0.1 0.1 3 -2.5");
        CHECK(u::format("{} {} {}", 1e20, 1e5, 100000.5) == "1e+20 1e+05 100000.5");
        CHECK(u::format("{} {}", 0.0001, 0.00001) == "1e-04 1e-05");
        CHECK(u::format("{} {}", FLT_MAX, DBL_MAX) ==
              "3.4028235e+38 1.7976931348623157e+308");
        CHECK(u::format("{}", std::numeric_limits<double>::denorm_min()) == "5e-324");
        CHECK(u::format("{} {}", 0.0, -0.0) == "0 -0");
        // Powers of two, whose digits the nearest of that many do not give.
        CHECK(u::format("{}", std::ldexp(1.0F, 90)) == "1.2379401e+27");
        CHECK(u::format("{}", std::ldexp(1.0, -1074 + 60)) ==
              u::format("{}", std::ldexp(1.0, -1014)));
        CHECK(u::format("{:.2f} {:.0f} {:8.3f} {:08.2f} {:+.1f}", 3.14159, 2.5, 1.0, -1.5,
                        0.25) == "3.14 2    1.000 -0001.50 +0.2");
        CHECK(u::format("{:e} {:.1E} {:g} {:G}", 1234.5, 1234.5, 0.00001, 1e20) ==
              "1.234500e+03 1.2E+03 1e-05 1E+20");
        CHECK(u::format("{:#} {:#} {:#.0f} {:#g} {:#.3}", 3.0, 1e20, 2.0, 1.5, 2.0) ==
              "3. 1.e+20 2. 1.50000 2.");
        CHECK(u::format("{:.3} {:.0} {:.3}", 1234.5, 5.0, 0.5) == "1.23e+03 5 0.5");
        const float inf = std::numeric_limits<float>::infinity();
        CHECK(u::format("{} {} {:F} [{:06}] [{:+}]", inf, -inf, inf, inf, inf) ==
              "inf -inf INF [   inf] [+inf]");
        CHECK(u::format("{} {:G}", std::fabs(std::numeric_limits<float>::quiet_NaN()),
                        std::fabs(std::numeric_limits<double>::quiet_NaN())) ==
              "nan NAN");
        CHECK(u::format("{:.400f}", 0.5).size() == 402);
    }

    TEST_CASE("the computer's language does not change a number") {
        const std::string before = std::setlocale(LC_NUMERIC, nullptr);
        for (const std::string_view name :
             { "de_DE.UTF-8", "ps_AF.UTF-8", "fr_FR.UTF-8" })
            if (std::setlocale(LC_NUMERIC, std::string(name).c_str()) != nullptr) break;
        CHECK(u::format("{} {:.2f}", 1.5, 2.25) == "1.5 2.25");
        std::setlocale(LC_NUMERIC, before.c_str());
    }

    TEST_CASE("texts, letters, bool and pointers") {
        const std::string name = "bat";
        // NOLINTNEXTLINE(custom-rmp-raw-pointer): what raylib's functions hand a game
        const char *c_string = "c";
        const std::string_view view = std::string_view("a view").substr(0, 3);
        CHECK(u::format("{} {} {} {}", name, c_string, view, "x") == "bat c a v x");
        CHECK(u::format("[{:6}] [{:>6}] [{:^6}] [{:.2}] [{:-<5.1}]", name, name, name,
                        name, name) == "[bat   ] [   bat] [ bat  ] [ba] [b----]");
        CHECK(u::format("{} {:d} {:s} {:#x} {:>6}", true, true, false, true, true) ==
              "true 1 false 0x1   true");
        CHECK(u::format("{} {:d} {:?} [{:3}]", 'a', 'a', '\n', 'b') ==
              "a 97 '\\n' [b  ]");
        CHECK(u::format("{:?}", std::string_view("a\t\"b\"\\\x01\r")) ==
              "\"a\\t\\\"b\\\"\\\\\\u{1}\\r\"");
        CHECK(u::format("{:?}", "\xFFz") == "\"\\x{ff}z\"");
        CHECK(u::format("{:?}", "\x80") == "\"\\x{80}\"");
        CHECK(u::format("{:?}", "\x1F ~\x7F") == "\"\\u{1f} ~\\u{7f}\"");
        CHECK(u::format("{:?}", "\u0080\u009F\u00A0") == "\"\\u{80}\\u{9f}\u00A0\"");
        CHECK(u::format("{} {}", nullptr, static_cast<const void *>(nullptr)) ==
              "0x0 0x0");
        int here = 0;
        CHECK(u::format("{}", static_cast<const void *>(&here)).starts_with("0x"));
        // NOLINTNEXTLINE(custom-rmp-raw-pointer): one that points nowhere
        const char *nothing = nullptr;
        CHECK(u::format("{}", nothing) == "(null)"); // where std::format is undefined
        CHECK(u::format("{}", std::string("a\0b", 3)) == std::string("a\0b", 3));
        std::array<char, 8> buffer{ 'h', 'i' };
        CHECK(u::format("{}", buffer.data()) == "hi");
    }

    TEST_CASE("a width counts columns, not bytes") {
        CHECK(u::format("[{:4}]", "ñ") == "[ñ   ]");
        CHECK(u::format("[{:4}]", "日") == "[日  ]"); // two columns
        CHECK(u::format("[{:>5}]", "a\xCC\x81") ==
              "[    a\xCC\x81]"); // an accent of its own: none
        CHECK(u::format("[{:.3}] [{:.1}]", "ñandú", "日") ==
              "[ñan] []"); // never half a letter
        CHECK(u::format("{:é^5} {:日>3}", 1, 2) == "éé1éé 日日2");
        CHECK(u::format("[{:3}]", "\xE6\x97") ==
              "[\xE6\x97 ]"); // cut short: a column a byte
        CHECK(u::format("[{:3}]", "\xFF\x80") == "[\xFF\x80 ]");
    }

    TEST_CASE("the first and the last letter of each width") {
        const auto columns = [](std::string_view letter) {
            return 4 -
                static_cast<int>(at_run_time("{:4}", letter).size() - letter.size());
        };
        // An accent of its own, an emoji's mark and what joins two of them: none after a
        // letter, whose they are, and the first of one with no letter before it.
        for (const std::string mark :
             { "\u0300", "\u036F", "\uFE00", "\uFE0F", "\u200D" }) {
            CHECK(columns("a" + mark) == 1);
            CHECK(columns("\u65E5" + mark) == 2);
            CHECK(columns(mark) == 1);
        }
        for (const std::string_view one :
             { "\u02FF", "\u0370", "\u10FF", "\u1160", "\u200C", "\u200E", "\u2328",
               "\u232B", "\uABFF", "\uD7A4", "\uFFDF", "\uFFE7", "\U0001F2FF",
               "\U0001F650", "\U0002FFFE" })
            CHECK(columns(one) == 1);
        for (const std::string_view two :
             { "\u1100", "\u115F", "\u2329", "\u232A", "\u2E80", "\u303E", "\uAC00",
               "\uD7A3", "\uFE10", "\uFE19", "\uFFE0", "\uFFE6", "\U0001F300",
               "\U0001F64F", "\U00020000", "\U0002FFFD", "\U0003FFFD" })
            CHECK(columns(two) == 2);
    }

    TEST_CASE("what a person takes for one letter is one, of however many it is made") {
        // Issue #189. Each is one letter: whole or not at all, as wide as its first.
        struct One {
            std::string letter;
            int columns;
        };
        const std::vector<One> ones{
            { "a", 1 },
            { "\u00E1", 1 },
            { "a\u0301", 1 },
            { "a\u0301\u0323\u0302", 1 },
            { "\U0001F469\u200D\U0001F4BB", 2 }, // a woman with a laptop
            { "\U0001F44D\U0001F3FD", 2 }, // a thumb and its skin
            { "\U0001F468\U0001F3FD\u200D\U0001F469\u200D\U0001F467", 2 }, // a family
            { "\u2764\uFE0F\u200D\U0001F525", 1 }, // a heart that is a sign, on fire
            { "\U0001F1EA\U0001F1F8", 1 }, // the two halves of a flag
            { "1\uFE0F\u20E3", 1 }, // a key of a telephone
            { "\u1112\u1161\u11AB", 2 }, // Korean, sound by sound
            { "\uD558\u11AB", 2 }, // ...the first two written already
            { "\uD55C", 2 },
            { "\u0E01\u0E33", 1 }, // Thai
            { "\u0915\u093F", 1 }, // Hindi
            { "\u0600\u0661", 1 }, // Arabic's sign of a number, before it
            { "\r\n", 1 },
        };
        for (const One &one : ones) {
            CAPTURE(one.letter);
            const std::string spaces(static_cast<std::size_t>(6 - one.columns), ' ');
            CHECK(u::format("{:>6}", one.letter) == spaces + one.letter);
            CHECK(u::format("{:<6}", one.letter) == one.letter + spaces);
            for (int width = 0; width < 6; ++width) {
                const std::string text = one.letter + "bcdef";
                const std::string cut = width < one.columns
                    ? std::string()
                    : text.substr(0,
                                  one.letter.size() +
                                      static_cast<std::size_t>(width - one.columns));
                CHECK(u::format("{:.{}}", text, width) == cut);
            }
        }
        // And side by side none of them takes from the next.
        for (const One &first : ones) {
            for (const One &second : ones) {
                if (first.letter == "\r\n" || second.letter == "\r\n") continue;
                CAPTURE(first.letter);
                CAPTURE(second.letter);
                CHECK(u::format("{:.{}}", first.letter + second.letter, first.columns) ==
                      first.letter);
            }
        }
    }

<<<<<<< HEAD
=======
    TEST_CASE("Korean's sounds are one syllable in the order they are said") {
        struct Sound {
            std::string text;
            int part; // first, second, third, the first two written, all three
        };
        const std::vector<Sound> sounds{
            { "\u1100", 1 }, { "\u115F", 1 }, { "\uA960", 1 }, { "\uA97C", 1 },
            { "\u1160", 2 }, { "\u11A7", 2 }, { "\uD7B0", 2 }, { "\uD7C6", 2 },
            { "\u11A8", 3 }, { "\u11FF", 3 }, { "\uD7CB", 3 }, { "\uD7FB", 3 },
            { "\uAC00", 4 }, { "\uAC1C", 4 }, { "\uAC01", 5 }, { "\uD7A3", 5 },
            { "\u1200", 0 }, { "a", 0 },
        };
        const auto joined = [](int last, int next) {
            if (last == 1) return next == 1 || next == 2 || next == 4 || next == 5;
            if (last == 2 || last == 4) return next == 2 || next == 3;
            return (last == 3 || last == 5) && next == 3;
        };
        for (const Sound &last : sounds) {
            for (const Sound &next : sounds) {
                CAPTURE(last.text);
                CAPTURE(next.text);
                const std::string both = last.text + next.text;
                const std::string first = u::format("{:.1}", both);
                const std::string one = first.empty() ? u::format("{:.2}", both) : first;
                // Of two letters of one column each, two columns take both.
                CHECK(one.starts_with(last.text));
                CHECK((one == both) == joined(last.part, next.part));
            }
        }
    }

    TEST_CASE("a flag is two halves, and a control is nobody's") {
        // What one column holds of the pieces, one after the other.
        const auto cut = [](const auto &...pieces) {
            std::string all;
            (all.append(pieces), ...);
            return u::format("{:.1}", all);
        };
        const std::string half = "\U0001F1EA";
        for (int halves = 1; halves < 7; ++halves) {
            std::string flags;
            for (int i = 0; i < halves; ++i) flags += half;
            CHECK(u::format("{:.1}", flags) == (halves == 1 ? half : half + half));
            // Each flag is a column, and so is a half with no other.
            CHECK(u::format("[{:<4}]", flags).size() ==
                  2 + flags.size() +
                      static_cast<std::size_t>(std::max(0, 4 - (halves + 1) / 2)));
        }
        CHECK(cut(half, "a", half) == half);
        // Behind what goes with the letter after it, a flag is still two halves.
        const std::string before = "\u0600";
        CHECK(cut(before, half, half, half) == before + half + half);
        for (const std::string control : { "\x01", "\x1F", "\x7F", "\u0080", "\u009F" }) {
            CHECK(cut(control, "\u0301") == control);
            CHECK(cut("a", control) == "a");
        }
    }

>>>>>>> ccr-efc98317-t8ebp2-cd
    TEST_CASE("what is not one letter is not made one") {
        const auto first = [](const std::string &text) {
            return u::format("{:.1}", text);
        };
        CHECK(first("a\u200Db") == "a\u200D"); // it joins pictures alone
        CHECK(first("\u2764\u200Da") == "\u2764\u200D");
        CHECK(first("\u2764\u2764") == "\u2764");
        CHECK(first("\u2764\u200D\u0301\u2764") == "\u2764\u200D\u0301");
        CHECK(first("\u2764\u200D\u200D\u2764") == "\u2764\u200D\u200D");
        CHECK(first("a\uFFF9\u0301") == "a"); // a control with a place of its own
        CHECK(first("\U0001F1EA\U0001F1F8\U0001F1EB\U0001F1F7") ==
              "\U0001F1EA\U0001F1F8"); // two flags
        CHECK(first("\n\u0301") == "\n"); // nothing goes on the end of a line
        CHECK(first("\u200B\u0301") == "\u200B");
        CHECK(first("\u0600\n") == "\u0600");
        CHECK(first("a\xCC") == "a"); // half an accent
        CHECK(u::format("{:.2}", "\u1112\u1112") == "\u1112\u1112"); // one syllable begun
        CHECK(u::format("{:.2}", "\uD55C\u1161") == "\uD55C");
        CHECK(u::format("{:.2}", "\u11AB\u1161") == "\u11AB\u1161"); // two, of a column
    }

    TEST_CASE("a list the game may write to is written like any other") {
        // Issue #187.
        std::array<int, 2> scores{ 3, 7 };
        CHECK(u::format("{}", std::span<int>(scores)) == "[3, 7]");
        CHECK(u::format("{}", std::span<const int>(scores)) == "[3, 7]");
        CHECK(u::format("{}", std::span<int, 2>(scores)) == "[3, 7]");
        CHECK(u::format("{}", std::span<const int, 2>(scores)) == "[3, 7]");
        std::vector<std::string> names{ "a", "b" };
        CHECK(u::format("{}", std::span(names)) == u::format("{}", names));
        CHECK(u::format("{}", std::span<int>()) == "[]");
    }

    TEST_CASE("a width or a precision that is another argument") {
        CHECK(u::format("[{:{}}] [{:.{}f}]", 7, 4, 3.14159, 2) == "[   7] [3.14]");
        CHECK(u::format("[{0:{1}.{2}f}]", 1.5, 7, 3) == "[  1.500]");
        CHECK(u::format("[{1:{0}}] [{2:.{0}f}]", 3, 1, 1.5) == "[  1] [1.500]");
        CHECK(at_run_time("[{:{}}] [{:.{}f}]", 7) == "[7] []"); // nobody checked it
        CHECK(u::format("[{:{}}]", 7, -4) == "[7]"); // where std::format throws
        CHECK(u::format("[{:.{}f}]", 1.5, -1) == "[1.500000]");
        CHECK(u::format("[{:{}}]", 7, 100'000) == "[7]");
        CHECK(u::format("{:{}}", 7, 99'999).size() == 99'999);
    }

    TEST_CASE("raylib's types, and rmp's, a number at a time") {
        CHECK(u::format("{}", Vector2{ 12.5F, 40 }) == "(12.5, 40)");
        CHECK(u::format("{:.1f}", Vector2{ 1, -2 }) == "(1.0, -2.0)");
        CHECK(u::format("{}", raylib::Vector2(3, 4)) == "(3, 4)");
        CHECK(u::format("{}", Rectangle{ 1, 2, 3.5F, 4 }) == "(1, 2, 3.5, 4)");
        CHECK(u::format("{} {:02x}", RED, BLACK) ==
              "(230, 41, 55, 255) (00, 00, 00, ff)");
    }

    TEST_CASE("lists") {
        const std::vector<int> numbers{ 1, 2, 3 };
        CHECK(u::format("{}", numbers) == "[1, 2, 3]");
        CHECK(u::format("{}", std::vector<int>{}) == "[]");
        CHECK(u::format("{::03} {:n} {:n:x}", numbers, numbers, numbers) ==
              "[001, 002, 003] 1, 2, 3 1, 2, 3");
        CHECK(u::format("[{:12}] [{:*>11}]", numbers, numbers) ==
              "[[1, 2, 3]   ] [**[1, 2, 3]]");
        CHECK(u::format("{}", std::vector<std::string>{ "a", "b\"" }) ==
              R"(["a", "b\""])");
        CHECK(u::format("{::>3}", std::vector<std::string>{ "a", "b" }) == "[  a,   b]");
        CHECK(u::format("{}", std::vector<char>{ 'a', '\'' }) == R"(['a', '\''])");
        CHECK(u::format("{}", std::vector<bool>{ true, false }) == "[true, false]");
        CHECK(u::format("{}", std::array{ 1.5F, 2.0F }) == "[1.5, 2]");
        CHECK(u::format("{}", std::span<const int>(numbers).subspan(1)) == "[2, 3]");
        CHECK(u::format("{}", std::deque<int>{ 4 }) == "[4]");
        CHECK(u::format("{}", std::vector<Vector2>{ { 1, 2 }, { 3, 4 } }) ==
              "[(1, 2), (3, 4)]");
        const std::vector<std::vector<int>> nested{ { 1 }, {}, { 2, 3 } };
        CHECK(u::format("{}", nested) == "[[1], [], [2, 3]]");
        CHECK(u::format("{:::02} {::n}", nested, nested) ==
              "[[01], [], [02, 03]] [1, , 2, 3]");
    }

    TEST_CASE("a type of the game's, once it has a to_string()") {
        const game::Enemy bat{ .name = "bat", .hp = 3 };
        CHECK(u::format("{}", bat) == "bat (3 hp)");
        CHECK(u::format("[{:12}]", bat) == "[bat (3 hp)  ]");
        CHECK(u::format("{}", game::Door::SHUT) == "shut");
        CHECK(u::format("{::}", std::vector<game::Enemy>{ bat, bat }) ==
              "[bat (3 hp), bat (3 hp)]");
    }

#if defined(__cpp_lib_format) && !defined(__APPLE__)
    TEST_CASE("std::format gives the same") {
        for (const std::string_view f :
             { "{}", "{:5}", "{:<5}|", "{:^7}", "{:x<7}", "{:+}", "{: }", "{:05}",
               "{:#x}", "{:#010b}", "{:o}", "{:X}", "{:d}" })
            for (const int n : { 0, 1, -1, 42, -300, INT_MAX, INT_MIN }) same(f, n);
        for (const std::string_view f :
             { "{}", "{:.3}", "{:.0}", "{:10.2f}", "{:e}", "{:.3E}", "{:g}", "{:.10G}",
               "{:+}", "{:012}", "{:<12}|", "{:^12}|", "{: .2f}", "{:F}", "{:#}" })
            for (const double n :
                 { 0.0, -0.0, 1.0, 0.1, -2.5, 1e15, 1e16, 1e17, 1e22, 1e-5, 123456.789,
                   1.0 / 3.0, DBL_MAX, DBL_MIN, HUGE_VAL, -HUGE_VAL }) {
                same(f, n);
                same(f, static_cast<float>(n));
            }
        for (const std::string_view f :
             { "{}", "{:6}|", "{:>6}", "{:.2}", "{:*^9.3}", "{:s}" })
            for (const std::string &s :
                 { std::string(), std::string("a"), std::string("hello") })
                same(f, s);
        for (const std::string_view f : { "{}", "{:d}", "{:>7}", "{:#x}" }) same(f, true);
        for (const std::string_view f : { "{}", "{:d}", "{:3}|", "{:x}" }) same(f, 'k');
    }
    TEST_CASE("the point that # asks for is at the end of a number of any length") {
        // Not asked of std::format: gcc 13's puts it before the last digit of a long one.
        for (const double n : { 1e300, -1e300, DBL_MAX, 3.3e126, 2.5, 0.0 })
            CHECK(u::format("{:#.0f}", n) == u::format("{:.0f}", n) + ".");
    }
    TEST_CASE("std::format gives the same for every power of two") {
        for (int e = -1074; e < 1024; ++e) same("{}", std::ldexp(1.0, e));
        for (int e = -149; e < 128; ++e) same("{}", -std::ldexp(1.0F, e));
    }
#endif

    TEST_CASE("a wrong format is refused, with what is wrong") {
        CHECK(wrong<int>("{}").empty());
        CHECK(wrong<>("{}") == "more {} than arguments");
        CHECK(wrong<int>("{} {}") == "more {} than arguments");
        CHECK(wrong<int>("{1}") == "more {} than arguments");
        CHECK(wrong<int>("{") ==
              "a { that is not closed, or something after the letter in the braces");
        CHECK(wrong<int>("{:") ==
              "a { that is not closed, or something after the letter in the braces");
        CHECK(wrong<int>("{:dd}") ==
              "a { that is not closed, or something after the letter in the braces");
        CHECK(wrong<int>("a } b") == "a } alone: write }} for one");
        CHECK(wrong<int, int>("{} {1}") ==
              "{} and {0} in one format: number them all, or none");
        CHECK(wrong<int, int>("{0} {}") ==
              "{} and {0} in one format: number them all, or none");
        CHECK(wrong<int, int>("{0:{}}") ==
              "{} and {0} in one format: number them all, or none");
        CHECK(wrong<int>("{:0}").empty());
        CHECK(wrong<int>("{:00}") == "a width of 0");
        CHECK(wrong<int>("{:9999999}") == "a number in the braces is out of all measure");
        CHECK(wrong<float>("{:.}") == "a . in the braces with no number after it");
        CHECK(wrong<int>("{:{}}") == "a { inside the braces with no argument for it");
        CHECK(wrong<int, float>("{:{}}") ==
              "a width or a precision that is not a whole number");
        CHECK(wrong<float, int>("{:.{1}}") ==
              "{} and {0} in one format: number them all, or none");
        CHECK(wrong<int, int>("{:{") == "a { inside the braces that is not closed");
        const std::string_view letter = "the letter in the braces is not for this type";
        CHECK(wrong<std::string>("{:d}") == letter);
        CHECK(wrong<int>("{:s}") == letter);
        CHECK(wrong<int>("{:f}") == letter);
        CHECK(wrong<float>("{:d}") == letter);
        CHECK(wrong<float>("{:a}") == letter);
        CHECK(wrong<int>("{:L}") == letter);
        CHECK(wrong<bool>("{:c}") == letter);
        CHECK(wrong<const void *>("{:x}") == letter);
        CHECK(wrong<Vector2>("{:x}") == letter);
        CHECK(wrong<Color>("{:f}") == letter);
        CHECK(wrong<std::vector<int>>("{:d}") == letter);
        CHECK(wrong<std::vector<int>>("{::s}") == letter);
        CHECK(wrong<std::vector<std::vector<int>>>("{:::s}") == letter);
        const std::string_view sign =
            "a sign, a # or a 0 for something that is not written as a number";
        CHECK(wrong<std::string>("{:+}") == sign);
        CHECK(wrong<std::string>("{:-}") == sign);
        CHECK(wrong<std::string>("{:#}") == sign);
        CHECK(wrong<bool>("{:05}") == sign);
        CHECK(wrong<char>("{:+}") == sign);
        CHECK(wrong<char>("{:+d}").empty());
        const std::string_view precision =
            "a precision for something that is neither a text nor a number with decimals";
        CHECK(wrong<int>("{:.2}") == precision);
        CHECK(wrong<bool>("{:.2}") == precision);
        CHECK(wrong<std::vector<int>>("{:.2}") == precision);
        CHECK(wrong<std::vector<int>>("{::{}}") ==
              "what an item of a list takes is written, and not in another argument");
        CHECK(wrong<std::vector<int>>("{::dd}") ==
              "something after the letter in the braces");
        CHECK(wrong<std::vector<int>>("{::.}") != "");
        CHECK(wrong<std::map<int, int>::key_type>("{}").empty());
    }

    TEST_CASE("a format nobody checked writes what it can") {
        CHECK(at_run_time("{} {}", 1) == "1 ");
        CHECK(at_run_time("a } b {", 1) == "a  b ");
        CHECK(at_run_time("{:d", 1) == "");
        CHECK(at_run_time("{:}x}", 5) == "5x");
    }

    TEST_CASE("a format the compiler did not check is said once, when it runs") {
        const Listening listening;
        rmp::detail::reset_reports_for_tests();
        for (int i = 0; i < 3; ++i) d::wrong_format("a width of 0");
        REQUIRE(logged.lines.size() == 1);
        CHECK(logged.lines[0].second == "UTILS: a width of 0");
        rmp::detail::reset_reports_for_tests();
    }

#if !defined(_WIN32)
    TEST_CASE("print leaves the line open, println ends it") {
        Caught out(STDOUT_FILENO);
        Caught err(STDERR_FILENO);
        rmp::utils::print("a{}", 1);
        rmp::utils::print(std::string("{}%d")); // a value, whatever is in it
        rmp::utils::print(2.5F);
        rmp::utils::println();
        rmp::utils::println("b {}", Vector2{ 1, 2 });
        rmp::utils::println(std::vector<int>{ 1, 2 });
        rmp::utils::println("100%");
        const std::string wrote = out.text();
        const std::string complained = err.text();
        CHECK(wrote == "a1{}%d2.5\nb (1, 2)\n[1, 2]\n100%\n");
        CHECK(complained.empty());
    }

    TEST_CASE("printerr writes a line on stderr") {
        Caught out(STDOUT_FILENO);
        Caught err(STDERR_FILENO);
        rmp::utils::printerr("no level called {}", "cave");
        rmp::utils::printerr(404);
        rmp::utils::printerr();
        const std::string wrote = out.text();
        const std::string complained = err.text();
        CHECK(wrote.empty());
        CHECK(complained == "no level called cave\n404\n\n");
    }
#endif

    TEST_CASE("with one of raylib's levels first, it is a line of the log") {
        const Listening listening;
        rmp::utils::println(LOG_WARNING, "{} lives", 1);
        rmp::utils::print(LOG_INFO, "100% {}", 2);
        rmp::utils::printerr(LOG_ERROR, "no {}", "file");
        rmp::utils::println(LOG_DEBUG, 7); // under raylib's level, which is LOG_INFO
        rmp::utils::println(LOG_ERROR, 7);
        rmp::utils::print(LOG_INFO, std::string("%s"));
        rmp::utils::printerr(LOG_INFO, 1.5);
        const std::vector<std::pair<int, std::string>> expected{
            { LOG_WARNING, "1 lives" }, { LOG_INFO, "100% 2" }, { LOG_ERROR, "no file" },
            { LOG_ERROR, "7" },         { LOG_INFO, "%s" },     { LOG_INFO, "1.5" },
        };
        CHECK(logged.lines == expected);
    }
}
