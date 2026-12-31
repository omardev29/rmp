#pragma once
// ---------------------------------------------------------------------------
// rmp::utils — a line on the console, for whoever is writing the game.
//
//     using namespace rmp::utils;
//
//     println("{} coins, {:.1f} s left", coins, seconds);  // 12 coins, 3.5 s left
//     println("{}", position);                             // (12.5, 40)
//     println(score);                                      // 120
//     printerr("no level called {}", name);                // on stderr
//     println(LOG_WARNING, "{} lives", lives);             // WARNING: 1 lives
//
// print() leaves the line open, println() and printerr() end it. With one of
// raylib's levels first (LOG_INFO, LOG_WARNING, LOG_ERROR...) any of the three
// goes through raylib's TraceLog() instead, a line of the game's log like the
// framework's own, which SetTraceLogLevel() silences.
//
// WHAT GOES IN THE BRACES is what std::format takes, and what comes out is what
// it gives: `{}`, `{0}`, `{:>8}`, `{:*^20}`, `{:+.2f}`, `{:#06x}`, `{:{}}`, and
// `{{` for a brace. A format that is wrong -- a brace with nothing for it, a
// `{:d}` for a text -- does not compile. It is not std::format itself because
// NetBSD's compiler, macOS before 13.3 and iOS before 16.3 have none. Two things
// it has not: `a` (a hexadecimal fraction) and `L` (the computer's language).
//
// WHAT IT PRINTS: texts, numbers, bool, char and void pointers; raylib's
// Vector2, Rectangle and Color, where what is after the colon is for each of
// their numbers; a std::vector, std::array or std::span of any of them, as
// [1, 2, 3], with `{::.1f}` for what each item takes; and a type of your own,
// once there is a to_string() beside it:
//
//     std::string to_string(const Enemy &e) {
//         return rmp::utils::format("{} ({} hp)", e.name, e.hp);
//     }
//
//     println("{}", enemy);                                // bat (3 hp)
//
// A game that prints nothing has none of this in it. On Android, where nobody
// sees what a program prints, it goes to logcat.
// ---------------------------------------------------------------------------

#include <raylib.h> // TraceLogLevel, Vector2, Rectangle, Color
#include <rmp/config.h>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace rmp::utils {

// What a format is checked against, and what it is filled with. Nothing in here
// is for a game to name.
namespace detail {

enum class Kind : std::uint8_t {
    BOOL,
    CHAR,
    INT,
    UINT,
    FLOAT,
    DOUBLE,
    TEXT,
    POINTER,
    FLOATS, // the numbers of a Vector2 or a Rectangle
    BYTES, // the numbers of a Color
    LIST,
};

// The kind of a type, and of what is in it when it is a list, or a list of lists.
struct Shape {
    Kind kind = Kind::INT;
    Kind item = Kind::INT;
    int depth = 0; // how many lists it is
};

// One argument, whatever it was. A text is looked at where it is, so an Arg
// lives no longer than the call it is made for.
struct Arg {
    Kind kind = Kind::INT;
    std::uint64_t whole =
        0; // BOOL, CHAR, INT (as it is in two's complement), UINT, POINTER
    double number = 0;
    std::string_view text = {};
    std::string own = {}; // what a to_string() gave
    std::vector<Arg> items = {};
};

// What is after the colon.
struct Spec {
    std::string_view fill = " "; // one character, which is one to four bytes
    char align = '\0';
    char sign = '\0'; // none said, which is '-': only of what is under zero
    bool alternate = false; // #
    bool zeros = false; // 0
    int width = 0;
    int precision = -1;
    int width_from = -1; // {:{}}: the argument that says it
    int precision_from = -1;
    char type = '\0';
    bool has_item = false; // {::}: what each item of a list takes
    std::string_view item = {};
};

// Not constexpr, and that is how a wrong format stops the compiler: the call it
// cannot make is in the error, with the sentence it was given. A compiler that
// does not ask while it compiles (GCC 10, NetBSD's) says it once when it runs.
void wrong_format(std::string_view why);

constexpr bool is_digit(char c) { return c >= '0' && c <= '9'; }

constexpr bool is_align(char c) { return c == '<' || c == '>' || c == '^'; }

constexpr std::size_t letter_size(char first) {
    const auto byte = static_cast<unsigned char>(first);
    return byte < 0xC0 ? 1 : byte < 0xE0 ? 2 : byte < 0xF0 ? 3 : 4;
}

// Reads a format from left to right. The same code asks it when it compiles and
// fills it when it runs, so the two cannot disagree.
struct Reader {
    std::string_view text;
    std::size_t at = 0;
    int next = 0; // the argument the next {} takes
    bool counted = false; // there was a {}
    bool named = false; // there was a {0}
    std::string_view wrong = {}; // empty while nothing is

    constexpr char peek(std::size_t ahead = 0) const {
        return at + ahead < text.size() ? text[at + ahead] : '\0';
    }

    constexpr bool take(char c) {
        if (at >= text.size() || text[at] != c) return false;
        ++at;
        return true;
    }

    constexpr void fail(std::string_view why) {
        if (wrong.empty()) {
            if (std::is_constant_evaluated()) wrong_format(why);
            wrong = why;
        }
        at = text.size();
    }

    constexpr int number() {
        int n = 0;
        while (is_digit(peek())) {
            if (n > 99'999) {
                fail("a number in the braces is out of all measure");
                return 0;
            }
            n = n * 10 + (peek() - '0');
            ++at;
        }
        return n;
    }

    // The argument a { is for, up to what follows its number.
    constexpr int argument() {
        const bool says = is_digit(peek());
        (says ? named : counted) = true;
        if (named && counted) {
            fail("{} and {0} in one format: number them all, or none");
            return 0;
        }
        if (says) return number();
        ++next;
        return next - 1;
    }

    // A width or a precision: a number, or the argument that has it.
    constexpr void size(int &value, int &from) {
        if (is_digit(peek())) {
            value = number();
        } else if (take('{')) {
            from = argument();
            if (!take('}')) fail("a { inside the braces that is not closed");
        }
    }

    // What is after the colon, up to its closing brace.
    constexpr Spec spec(bool list) {
        Spec out;
        const std::size_t letter = at < text.size() ? letter_size(text[at]) : 1;
        if (is_align(peek(letter)) && peek() != '{' && peek() != '}' &&
            (!list || peek() != ':')) {
            out.fill = text.substr(at, letter);
            out.align = peek(letter);
            at += letter + 1;
        } else if (is_align(peek())) {
            out.align = peek();
            ++at;
        }
        if (peek() == '+' || peek() == '-' || peek() == ' ') {
            out.sign = peek();
            ++at;
        }
        out.alternate = take('#');
        out.zeros = take('0');
        if (peek() == '0') fail("a width of 0");
        size(out.width, out.width_from);
        if (take('.')) {
            out.precision = 0;
            if (!is_digit(peek()) && peek() != '{')
                fail("a . in the braces with no number after it");
            size(out.precision, out.precision_from);
        }
        if (peek() != '}' && peek() != ':' && at < text.size()) {
            out.type = peek();
            ++at;
        }
        if (list && take(':')) {
            out.has_item = true;
            const std::size_t from = at;
            while (at < text.size() && peek() != '}' && peek() != '{') ++at;
            out.item = text.substr(from, at - from);
            if (peek() == '{')
                fail("what an item of a list takes is written, and not in another "
                     "argument");
        }
        return out;
    }
};

constexpr bool one_of(char type, std::string_view these) {
    return these.find(type) != std::string_view::npos;
}

// What is wrong with asking that of that kind; nothing, when it is right.
constexpr std::string_view refused(Kind kind, const Spec &spec) {
    const bool number =
        kind == Kind::FLOAT || kind == Kind::DOUBLE || kind == Kind::FLOATS;
    const bool whole = kind == Kind::INT || kind == Kind::UINT || kind == Kind::BYTES;
    const bool as_number =
        number || (whole && spec.type == '\0') || one_of(spec.type, "bBdoxX");
    if (spec.type != '\0') {
        const std::string_view takes = number ? "eEfFgG"
            : whole                           ? "bBcdoxX"
            : kind == Kind::BOOL              ? "bBdosxX"
            : kind == Kind::CHAR              ? "bBcdoxX?"
            : kind == Kind::TEXT              ? "s?"
            : kind == Kind::POINTER           ? "p"
                                              : "n";
        if (!one_of(spec.type, takes))
            return "the letter in the braces is not for this type";
    }
    if (!as_number && (spec.sign != '\0' || spec.alternate || spec.zeros))
        return "a sign, a # or a 0 for something that is not written as a number";
    if ((spec.precision >= 0 || spec.precision_from >= 0) && !number &&
        kind != Kind::TEXT)
        return "a precision for something that is neither a text nor a number with "
               "decimals";
    return {};
}

// Whether a format is right for these arguments: the sentence that says why not.
constexpr std::string_view check(std::string_view format, std::span<const Shape> shapes) {
    Reader reader{ .text = format };
    const auto size_is_whole = [&](int from) {
        if (from < 0) return;
        if (std::cmp_greater_equal(from, shapes.size()))
            reader.fail("a { inside the braces with no argument for it");
        else if (const Kind kind = shapes[static_cast<std::size_t>(from)].kind;
                 kind != Kind::INT && kind != Kind::UINT)
            reader.fail("a width or a precision that is not a whole number");
    };
    while (reader.at < format.size()) {
        if (reader.take('}')) {
            if (!reader.take('}')) reader.fail("a } alone: write }} for one");
            continue;
        }
        if (!reader.take('{')) {
            ++reader.at;
            continue;
        }
        if (reader.take('{')) continue;
        const int arg = reader.argument();
        if (!reader.wrong.empty()) break;
        if (std::cmp_greater_equal(arg, shapes.size())) {
            reader.fail("more {} than arguments");
            break;
        }
        const Shape shape = shapes[static_cast<std::size_t>(arg)];
        if (reader.take(':')) {
            Spec spec = reader.spec(shape.kind == Kind::LIST);
            size_is_whole(spec.width_from);
            size_is_whole(spec.precision_from);
            Kind kind = shape.kind;
            for (int depth = shape.depth;; --depth) {
                if (const std::string_view why = refused(kind, spec); !why.empty())
                    reader.fail(why);
                if (!spec.has_item || !reader.wrong.empty()) break;
                Reader item{ .text = spec.item };
                kind = depth > 1 ? Kind::LIST : shape.item;
                spec = item.spec(kind == Kind::LIST);
                if (item.at < item.text.size())
                    reader.fail("something after the letter in the braces");
                if (!item.wrong.empty()) reader.fail(item.wrong);
            }
        }
        if (reader.wrong.empty() && !reader.take('}'))
            reader.fail(
                "a { that is not closed, or something after the letter in the braces");
    }
    return reader.wrong;
}

template <class T> using Bare = std::remove_cvref_t<T>;

template <class T>
concept HasToString = requires(const T &value) {
    { to_string(value) } -> std::convertible_to<std::string>;
};

// Not nullptr, which C++20 lets turn into a text of no address.
template <class T>
concept Textual =
    std::convertible_to<const T &, std::string_view> && !std::same_as<T, std::nullptr_t>;

// What it gives has to be in it: a text made on the way out of a list would be
// gone before it is written.
template <class T>
concept HoldsItsItems = requires(const T &value) {
    value.size();
    value.end();
    // Of a std::span<int> it is one the game may write to.
    requires std::same_as<decltype(*value.begin()), const typename T::value_type &> ||
        std::same_as<decltype(*value.begin()), typename T::value_type &>;
};
// A std::vector<bool>, which holds bits.
template <class T>
concept HoldsBits = requires(const T &value) {
    value.size();
    requires std::same_as<typename T::value_type, bool>;
};
template <class T>
concept List = HoldsItsItems<T> || HoldsBits<T>;

template <class T>
inline constexpr bool IS_ONE_OF_RAYLIBS = std::derived_from<T, Vector2> ||
    std::derived_from<T, Rectangle> || std::derived_from<T, Color>;

template <class T> constexpr Shape shape_of() {
    using V = Bare<T>;
    if constexpr (HasToString<V> || Textual<V>) {
        return { .kind = Kind::TEXT };
    } else if constexpr (std::same_as<V, bool>) {
        return { .kind = Kind::BOOL };
    } else if constexpr (std::same_as<V, char>) {
        return { .kind = Kind::CHAR };
    } else if constexpr (std::integral<V> && sizeof(V) <= sizeof(std::uint64_t) &&
                         !std::same_as<V, wchar_t> && !std::same_as<V, char8_t> &&
                         !std::same_as<V, char16_t> && !std::same_as<V, char32_t>) {
        return { .kind = std::signed_integral<V> ? Kind::INT : Kind::UINT };
    } else if constexpr (std::same_as<V, float> || std::same_as<V, double>) {
        return { .kind = std::same_as<V, float> ? Kind::FLOAT : Kind::DOUBLE };
    } else if constexpr (std::is_class_v<V> && IS_ONE_OF_RAYLIBS<V>) {
        return { .kind = std::derived_from<V, Color> ? Kind::BYTES : Kind::FLOATS };
    } else if constexpr (std::same_as<std::decay_t<V>, void *> ||
                         std::same_as<std::decay_t<V>, const void *> ||
                         std::same_as<V, std::nullptr_t>) {
        return { .kind = Kind::POINTER };
    } else if constexpr (List<V>) {
        const Shape inside = shape_of<typename V::value_type>();
        return { .kind = Kind::LIST,
                 .item = inside.kind == Kind::LIST ? inside.item : inside.kind,
                 .depth = inside.depth + 1 };
    } else {
        static_assert(!sizeof(V),
                      "rmp::utils does not know how to write this type. For one of "
                      "yours, an enum too, put `std::string to_string(const YourType &)` "
                      "beside it");
        return {};
    }
}

template <class T> Arg arg_of(const T &value RMP_LIFETIMEBOUND) {
    constexpr Kind KIND = shape_of<T>().kind;
    Arg out{ .kind = KIND };
    if constexpr (HasToString<Bare<T>>) {
        out.own = to_string(value);
    } else if constexpr (KIND == Kind::TEXT) {
        if constexpr (std::is_pointer_v<T>) {
            out.text =
                value != nullptr ? std::string_view(value) : std::string_view("(null)");
        } else {
            out.text = value;
        }
    } else if constexpr (KIND == Kind::CHAR) {
        out.whole = static_cast<unsigned char>(value);
    } else if constexpr (std::integral<Bare<T>>) {
        out.whole = static_cast<std::uint64_t>(static_cast<std::int64_t>(value));
    } else if constexpr (KIND == Kind::FLOAT || KIND == Kind::DOUBLE) {
        out.number = static_cast<double>(value);
    } else if constexpr (KIND == Kind::POINTER) {
        if constexpr (!std::same_as<Bare<T>, std::nullptr_t>)
            out.whole =
                static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(value));
    } else if constexpr (std::derived_from<T, Vector2>) {
        out.items = { detail::arg_of(value.x), detail::arg_of(value.y) };
    } else if constexpr (std::derived_from<T, Rectangle>) {
        out.items = { detail::arg_of(value.x), detail::arg_of(value.y),
                      detail::arg_of(value.width), detail::arg_of(value.height) };
    } else if constexpr (std::derived_from<T, Color>) {
        out.items = { detail::arg_of(value.r), detail::arg_of(value.g),
                      detail::arg_of(value.b), detail::arg_of(value.a) };
    } else if constexpr (List<T>) {
        out.items.reserve(static_cast<std::size_t>(value.size()));
        for (const auto &item : value) {
            // A vector<bool> has no bools to look at, only what turns into one.
            out.items.push_back(detail::arg_of<typename T::value_type>(item));
        }
    }
    return out;
}

std::string filled(std::string_view format, std::span<const Arg> args);
std::string written(const Arg &value);

enum class Place : std::uint8_t { OUT, OUT_LINE, ERROR_LINE };
void put(Place place, const std::string &text);
void put(TraceLogLevel level, const std::string &text);

// A text written in the code is a format, and anything else alone is a value: a
// std::string with a brace in it is printed as it is.
template <class T>
concept Value =
    !(std::is_array_v<std::remove_reference_t<T>> &&
      std::same_as<std::remove_extent_t<std::remove_reference_t<T>>, const char>);

// A format for arguments of those types, checked when it compiles: a text
// written in the code turns into one.
template <class... A> class BasicFormat {
public:
    template <std::convertible_to<std::string_view> S>
#if defined(__cpp_consteval)
    consteval
#else
    constexpr
#endif
        // NOLINTNEXTLINE(google-explicit-constructor): the text of println("{}", x) is one
        BasicFormat(const S &text)
        : _text(text) {
        constexpr std::array<Shape, sizeof...(A)> SHAPES{ shape_of<A>()... };
        if (const std::string_view why = check(_text, SHAPES); !why.empty())
            wrong_format(why);
    }

    constexpr std::string_view text() const { return _text; }

private:
    std::string_view _text;
};

template <class... A> using Format = BasicFormat<std::type_identity_t<A>...>;

} // namespace detail

// The text itself, for a file's name or a to_string(). It is not translated: a
// text a player reads is an rmp::Text. Write it whole, rmp::utils::format(): a
// format() alone with a std::string in it can also be std::format's.
template <class... A> std::string format(detail::Format<A...> text, const A &...args) {
    const std::array<detail::Arg, sizeof...(A)> all{ detail::arg_of(args)... };
    return detail::filled(text.text(), all);
}

// ---------------------------------------------------------------------------
// print: with no end of line
// ---------------------------------------------------------------------------

// The text with its braces filled, on stdout, the line left open.
template <class... A> void print(detail::Format<A...> text, const A &...args) {
    detail::put(detail::Place::OUT, utils::format<A...>(text, args...));
}
// A value alone, as {} writes it, on stdout, the line left open.
template <detail::Value T> void print(T &&value) {
    detail::put(detail::Place::OUT, detail::written(detail::arg_of(value)));
}
// The same in the game's log, with one of raylib's levels: a whole line, always.
template <class... A>
void print(TraceLogLevel level, detail::Format<A...> text, const A &...args) {
    detail::put(level, utils::format<A...>(text, args...));
}
// A value alone, in the log.
template <detail::Value T> void print(TraceLogLevel level, T &&value) {
    detail::put(level, detail::written(detail::arg_of(value)));
}

// ---------------------------------------------------------------------------
// println: a line
// ---------------------------------------------------------------------------

// An empty line.
inline void println() { detail::put(detail::Place::OUT_LINE, {}); }
// The text with its braces filled, and the end of the line, on stdout.
template <class... A> void println(detail::Format<A...> text, const A &...args) {
    detail::put(detail::Place::OUT_LINE, utils::format<A...>(text, args...));
}
// A value alone, as {} writes it, and the end of the line, on stdout.
template <detail::Value T> void println(T &&value) {
    detail::put(detail::Place::OUT_LINE, detail::written(detail::arg_of(value)));
}
// The same in the game's log, with one of raylib's levels: a whole line, always.
template <class... A>
void println(TraceLogLevel level, detail::Format<A...> text, const A &...args) {
    detail::put(level, utils::format<A...>(text, args...));
}
// A value alone, in the log.
template <detail::Value T> void println(TraceLogLevel level, T &&value) {
    detail::put(level, detail::written(detail::arg_of(value)));
}

// ---------------------------------------------------------------------------
// printerr: a line, on stderr
// ---------------------------------------------------------------------------

// An empty line, on stderr.
inline void printerr() { detail::put(detail::Place::ERROR_LINE, {}); }
// The text with its braces filled, and the end of the line, on stderr.
template <class... A> void printerr(detail::Format<A...> text, const A &...args) {
    detail::put(detail::Place::ERROR_LINE, utils::format<A...>(text, args...));
}
// A value alone, as {} writes it, and the end of the line, on stderr.
template <detail::Value T> void printerr(T &&value) {
    detail::put(detail::Place::ERROR_LINE, detail::written(detail::arg_of(value)));
}
// The same in the game's log, with one of raylib's levels: a whole line, always.
template <class... A>
void printerr(TraceLogLevel level, detail::Format<A...> text, const A &...args) {
    detail::put(level, utils::format<A...>(text, args...));
}
// A value alone, in the log.
template <detail::Value T> void printerr(TraceLogLevel level, T &&value) {
    detail::put(level, detail::written(detail::arg_of(value)));
}

} // namespace rmp::utils
