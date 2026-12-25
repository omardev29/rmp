// ---------------------------------------------------------------------------
// Properties of rmp::utils (src/rmp/utils/utils.cpp): what comes out of a
// format is what std::format gives, for any number, any text and any format the
// two take; and a format nobody checked, whatever is in it, writes something and
// ends.
// ---------------------------------------------------------------------------

#include "check.h"
#include "gen.h"

#include "../../src/rmp/internal.h"

#include <rmp/utils.h>

#include <doctest.h>
#include <rapidcheck.h>

#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if __has_include(<format>) && !defined(__APPLE__)
#include <format>
#endif

// covers: rmp::utils::format [template]
// covers: rmp::utils::print [template]
// covers: rmp::utils::printerr [template]
// covers: rmp::utils::printerr()
// covers: rmp::utils::println [template]
// covers: rmp::utils::println()

namespace {

namespace d = rmp::utils::detail;

template <class... A> std::string_view wrong(std::string_view text) {
    const std::array<d::Shape, sizeof...(A)> shapes{ d::shape_of<A>()... };
    return d::check(text, shapes);
}

template <class... A> std::string ours(std::string_view text, const A &...args) {
    const std::array<d::Arg, sizeof...(A)> all{ d::arg_of(args)... };
    return d::filled(text, all);
}

// Mostly what a person writes between the braces, in its order.
std::string any_spec(std::string_view letters) {
    const auto maybe = [](std::string_view these) {
        const int at = *rc::gen::inRange(0, static_cast<int>(these.size()) * 2);
        return std::cmp_less(at, these.size())
            ? std::string(these.substr(static_cast<std::size_t>(at), 1))
            : std::string();
    };
    std::string spec;
    if (const std::string align = maybe("<>^"); !align.empty())
        spec = maybe("*x0- ") + align;
    spec += maybe("+- ") + maybe("#") + maybe("0");
    if (*rc::gen::arbitrary<bool>()) spec += std::to_string(*rc::gen::inRange(1, 40));
    if (*rc::gen::inRange(0, 3) == 0)
        spec += "." + std::to_string(*rc::gen::inRange(0, 25));
    return spec + maybe(letters);
}

#if defined(__cpp_lib_format) && !defined(__APPLE__)
template <class T> void same_as_the_standard(std::string_view letters, const T &value) {
    const std::string spec = any_spec(letters);
#if defined(_LIBCPP_VERSION)
    // libc++ 21 leaves zeros out of {:#g}, which are what the # is for: 0.84200
    // for 0.842, where printf and libstdc++ write 0.842000.
    if (spec.find('#') != std::string::npos && spec.find_last_of("gG") == spec.size() - 1)
        return;
#elif defined(__GLIBCXX__)
    // And gcc 13's puts the point of {:#.0f} before the last digit of a number of more than
    // 126, where printf, and ours, have it at the end (tests/utils_test.cpp).
    if constexpr (std::is_same_v<T, double>)
        if (std::fabs(value) > 1e120 && spec.find('#') != std::string::npos &&
            (spec.ends_with(".0f") || spec.ends_with(".0F")))
            return;
#endif
    const std::string text = "a{:" + spec + "}b{}";
    if (!wrong<T, T>(text).empty()) return; // where we take less: the unit tests say what
    RC_ASSERT(ours(text, value, value) ==
              std::vformat(text, std::make_format_args(value, value)));
}
#endif

// Anything at all, and mostly braces.
std::string any_format() {
    if (*rc::gen::inRange(0, 4) == 0) return *rmp::test::gen::hostile_string();
    const auto pieces = *rc::gen::container<
        std::vector<std::string>>(rc::gen::elementOf(std::vector<std::string>{
        "{", "}", ":", "0", "1", "9", "{}", ".", "+", "#",    "<",
        "^", "*", "x", "f", "s", "?", "n",  "é", "a", "\xFF", std::string(1, '\0') }));
    std::string text;
    for (const std::string &piece : pieces) text += piece;
    return text;
}

struct Quiet {
    Quiet() {
        // NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's TraceLogCallback, a C signature
        SetTraceLogCallback([](int, const char *, va_list) {});
    }
    ~Quiet() { SetTraceLogCallback(nullptr); }
    Quiet(const Quiet &) = delete;
    Quiet &operator=(const Quiet &) = delete;
};

} // namespace

TEST_SUITE("property: utils") {
#if defined(__cpp_lib_format) && !defined(__APPLE__)
    TEST_CASE("what comes out is what std::format gives") {
        rmp::test::check("utils: whole numbers",
                         [](std::int64_t n, std::uint64_t u, std::int8_t small) {
                             same_as_the_standard("bBdoxX", n);
                             same_as_the_standard("bBdoxX", u);
                             same_as_the_standard("bBdoxX", small);
                         });
        rmp::test::check("utils: numbers with decimals", [] {
            same_as_the_standard("eEfFgG", *rmp::test::gen::hostile_double());
            same_as_the_standard("eEfFgG", *rmp::test::gen::hostile_float());
        });
        rmp::test::check("utils: texts, letters and bool", [](bool b) {
            // One byte a letter: where they are more, gcc's std::format counts bytes.
            const auto text =
                *rc::gen::container<std::string>(rc::gen::inRange<char>(' ', '\x7F'));
            same_as_the_standard("s", text);
            same_as_the_standard("d", *rc::gen::inRange<char>(' ', '\x7F'));
            same_as_the_standard("sdxb", b);
        });
    }
#endif

    TEST_CASE("the fewest digits read back as the number") {
        rmp::test::check("utils: {} reads back", [] {
            const double n = *rmp::test::gen::hostile_double();
            const std::string text = rmp::utils::format("{}", n);
            if (n == n) RC_ASSERT(std::strtod(text.c_str(), nullptr) == n);
            const float f = *rmp::test::gen::hostile_float();
            const std::string single = rmp::utils::format("{}", f);
            if (f == f) RC_ASSERT(std::strtof(single.c_str(), nullptr) == f);
        });
    }

    TEST_CASE("any format at all ends, and one that is right is filled") {
        rmp::test::check("utils: any format over any arguments", [](int n, bool b) {
            const std::string text = any_format();
            const std::string word = *rmp::test::gen::hostile_string();
            const float f = *rmp::test::gen::hostile_float();
            const Rectangle box = *rmp::test::gen::hostile_rect();
            const std::vector<std::string> list{ word, word };
            const std::string all = ours(text, n, word, f, b, box, list);
            const bool right =
                wrong<int, std::string, float, bool, Rectangle, decltype(list)>(text)
                    .empty();
            if (right && text.find_first_of("{}") == std::string::npos)
                RC_ASSERT(all == text);
        });
        rmp::test::check("utils: a text is a value, whatever is in it", [] {
            const std::string text = *rmp::test::gen::hostile_string();
            RC_ASSERT(d::written(d::arg_of(text)) == text);
            RC_ASSERT(rmp::utils::format("{}", text) == text);
        });
    }

    TEST_CASE("print, println and printerr take anything") {
        const Quiet quiet;
        rmp::test::check(
            "utils: a line of the log out of any text and any number", [](int n) {
                const std::string text = *rmp::test::gen::hostile_string();
                rmp::utils::print(LOG_INFO, "{} {}", text, n);
                rmp::utils::println(LOG_INFO, text);
                rmp::utils::printerr(LOG_WARNING, *rmp::test::gen::hostile_rect());
            });
        rmp::utils::println();
        rmp::utils::printerr();
    }
}
