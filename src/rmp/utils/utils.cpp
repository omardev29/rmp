// ===========================================================================
// rmp::utils — see include/rmp/utils.h.
//
// The half of the formatter that runs. The header turns every argument into an
// Arg, which has one type whatever was printed, so all of this is compiled once
// and a println() of the game's is a call and little more. What was wrong with
// a format was said when it compiled; here a field that makes no sense writes
// nothing, and nothing ever throws.
//
// What comes out is std::format's, character for character: tests/utils_test.cpp
// and tests/property/utils_prop.cpp ask both the same thing and compare.
// ===========================================================================

#include <rmp/utils.h>
#include <rmp/generated/project.h>

#include "../internal.h"
#include "../save/number_internal.h" // CNumbers, shortest_digits
#include "letters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <span>
#include <utility>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace rmp::utils::detail {

namespace {

// ---------------------------------------------------------------------------
// How wide a text is on the console
// ---------------------------------------------------------------------------

// One character of UTF-8, or a byte that is none.
struct Letter {
    std::string_view bytes;
    std::uint32_t code = 0;
    bool valid = false;
};

Letter letter_at(std::string_view text, std::size_t at) {
    const std::size_t size = letter_size(text[at]);
    Letter out{ .bytes = text.substr(at, 1),
                .code = static_cast<unsigned char>(text[at]) };
    if (size == 1) {
        out.valid = out.code < 0x80;
        return out;
    }
    if (at + size > text.size()) return out;
    std::uint32_t code = out.code & (0x7FU >> size);
    for (const char next : text.substr(at + 1, size - 1)) {
        const auto byte = static_cast<unsigned char>(next);
        if ((byte & 0xC0U) != 0x80U) return out;
        code = (code << 6U) | (byte & 0x3FU);
    }
    return { .bytes = text.substr(at, size), .code = code, .valid = true };
}

// The ones that take two columns, as C++ lists them ([format.string.std]).
struct CodeRange {
    std::uint32_t first;
    std::uint32_t last;
};
constexpr std::array<CodeRange, 14> TWO_COLUMNS{ {
    { 0x1100, 0x115F },
    { 0x2329, 0x232A },
    { 0x2E80, 0x303E },
    { 0x3040, 0xA4CF },
    { 0xAC00, 0xD7A3 },
    { 0xF900, 0xFAFF },
    { 0xFE10, 0xFE19 },
    { 0xFE30, 0xFE6F },
    { 0xFF00, 0xFF60 },
    { 0xFFE0, 0xFFE6 },
    { 0x1F300, 0x1F64F },
    { 0x1F900, 0x1F9FF },
    { 0x20000, 0x2FFFD },
    { 0x30000, 0x3FFFD },
} };

int columns_of(std::uint32_t code) {
    return std::ranges::any_of(TWO_COLUMNS,
                               [code](const CodeRange &range) {
                                   return code >= range.first && code <= range.last;
                               })
        ? 2
        : 1;
}

constexpr std::uint32_t JOINER = 0x200D;

// What Unicode's rules ask of a code point (UAX #29). The three sounds are Korean's,
// which are written as one syllable; OPEN and SHUT are the syllables written already,
// that a third sound still goes into and that it does not.
enum class Part : std::uint8_t {
    OTHER,
    BREAKS, // a control, or no UTF-8: alone, whatever is beside it
    ONTO_THE_LAST,
    ONTO_THE_NEXT,
    FLAG, // half of one
    FIRST_SOUND,
    SECOND_SOUND,
    THIRD_SOUND,
    OPEN,
    SHUT,
};

bool within(std::uint32_t code, std::uint32_t first, std::uint32_t last) {
    return code >= first && code <= last;
}

Part korean(std::uint32_t code) {
    if (within(code, 0x1100, 0x115F) || within(code, 0xA960, 0xA97C))
        return Part::FIRST_SOUND;
    if (within(code, 0x1160, 0x11A7) || within(code, 0xD7B0, 0xD7C6))
        return Part::SECOND_SOUND;
    if (within(code, 0x11A8, 0x11FF) || within(code, 0xD7CB, 0xD7FB))
        return Part::THIRD_SOUND;
    if (within(code, 0xAC00, 0xD7A3))
        return (code - 0xAC00) % 28 == 0 ? Part::OPEN : Part::SHUT;
    return Part::OTHER;
}

Part part_of(const Letter &letter) {
    const std::uint32_t code = letter.code;
    if (!letter.valid || code < 0x20 || within(code, 0x7F, 0x9F)) return Part::BREAKS;
    if (code < 0xAD) return Part::OTHER;
    if (is_in(ONTO_THE_LAST, code)) return Part::ONTO_THE_LAST;
    if (within(code, 0x1F1E6, 0x1F1FF)) return Part::FLAG;
    if (is_in(ONTO_THE_NEXT, code)) return Part::ONTO_THE_NEXT;
    return is_in(CONTROLS, code) ? Part::BREAKS : korean(code);
}

bool one_syllable(Part last, Part next) {
    if (last == Part::FIRST_SOUND)
        return next == Part::FIRST_SOUND || next == Part::SECOND_SOUND ||
            next == Part::OPEN || next == Part::SHUT;
    if (last == Part::SECOND_SOUND || last == Part::OPEN)
        return next == Part::SECOND_SOUND || next == Part::THIRD_SOUND;
    return (last == Part::THIRD_SOUND || last == Part::SHUT) &&
        next == Part::THIRD_SOUND;
}

// What a person takes for one letter, of however many code points, and its columns:
// its first one's, as C++ counts them.
struct Seen {
    std::string_view bytes;
    int columns = 0;
};

Seen seen_at(std::string_view text, std::size_t at) {
    const Letter first = letter_at(text, at);
    Seen out{ .bytes = first.bytes, .columns = columns_of(first.code) };
    Part last = part_of(first);
    if (last == Part::BREAKS) {
        // Two of them are one all the same: the end of a line, on Windows.
        if (text.substr(at, 2) == "\r\n") out.bytes = text.substr(at, 2);
        return out;
    }
    bool picture = is_in(PICTURES, first.code); // with nothing but marks since
    bool joined = false; // ...and the joiner the last of them
    bool half_a_flag = last == Part::FLAG;
    std::size_t end = at + first.bytes.size();
    while (end < text.size()) {
        const Letter letter = letter_at(text, end);
        const Part next = part_of(letter);
        const bool is_picture = next == Part::OTHER && is_in(PICTURES, letter.code);
        const bool same = next == Part::ONTO_THE_LAST ||
            (last == Part::ONTO_THE_NEXT && next != Part::BREAKS) ||
            (joined && is_picture) || (half_a_flag && next == Part::FLAG) ||
            one_syllable(last, next);
        if (!same) break;
        joined = picture && letter.code == JOINER;
        // A second joiner joins nothing.
        if (next != Part::ONTO_THE_LAST || joined) picture = is_picture;
        half_a_flag = next == Part::FLAG && last != Part::FLAG;
        last = next;
        end += letter.bytes.size();
    }
    out.bytes = text.substr(at, end - at);
    return out;
}

int columns_of(std::string_view text) {
    int columns = 0;
    for (std::size_t at = 0; at < text.size();) {
        const Seen letter = seen_at(text, at);
        columns += letter.columns;
        at += letter.bytes.size();
    }
    return columns;
}

// As much of it as fits in that many columns.
std::string_view cut(std::string_view text, int columns) {
    std::size_t at = 0;
    while (at < text.size()) {
        const Seen letter = seen_at(text, at);
        columns -= letter.columns;
        if (columns < 0) break;
        at += letter.bytes.size();
    }
    return text.substr(0, at);
}

void pad(std::string &out, std::string_view body, const Spec &spec, char side) {
    const int missing = spec.width > 0 ? spec.width - columns_of(body) : 0;
    if (spec.align != '\0') side = spec.align;
    const int before = missing <= 0 || side == '<' ? 0
        : side == '>'                              ? missing
                                                   : missing / 2;
    for (int i = 0; i < before; ++i) out += spec.fill;
    out += body;
    for (int i = before; i < missing; ++i) out += spec.fill;
}

// ---------------------------------------------------------------------------
// Numbers
// ---------------------------------------------------------------------------

// The zeros of {:05} go between the sign, or the 0x, and the digits.
void pad_number(std::string &out, std::string head, std::string_view digits,
                const Spec &spec, bool finite = true) {
    if (spec.zeros && spec.align == '\0' && finite) {
        const auto size = static_cast<int>(head.size() + digits.size());
        if (size < spec.width)
            head.append(static_cast<std::size_t>(spec.width - size), '0');
    }
    pad(out, head += digits, spec, '>');
}

std::string sign_of(bool negative, const Spec &spec) {
    if (negative) return "-";
    return spec.sign == '+' || spec.sign == ' ' ? std::string(1, spec.sign)
                                                : std::string();
}

void put_whole(std::string &out, std::uint64_t magnitude, bool negative,
               const Spec &spec) {
    const char type = spec.type;
    if (type == 'c') {
        // Where std::format throws, at a number that is no char, there is none.
        const std::uint64_t byte = negative ? 256 - magnitude : magnitude;
        const bool is_char = magnitude <= (negative ? 128U : 255U);
        pad(out, is_char ? std::string(1, static_cast<char>(byte)) : std::string(), spec,
            '<');
        return;
    }
    const std::uint64_t base = type == 'x' || type == 'X' ? 16
        : type == 'b' || type == 'B'                      ? 2
        : type == 'o'                                     ? 8
                                                          : 10;
    std::string head = sign_of(negative, spec);
    if (spec.alternate && base == 8 && magnitude != 0) head += '0';
    if (spec.alternate && (base == 16 || base == 2)) (head += '0') += type;
    const std::string_view digits = type == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
    std::string text;
    do {
        text += digits[static_cast<std::size_t>(magnitude % base)];
        magnitude /= base;
    } while (magnitude != 0);
    std::ranges::reverse(text);
    pad_number(out, std::move(head), text, spec);
}

// What printf makes of a number, however long it is.
// NOLINTNEXTLINE(modernize-avoid-variadic-functions,custom-rmp-raw-pointer): printf, so the compiler reads its format
RMP_PRINTF_FORMAT(1, 2) std::string printed(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list again;
    va_copy(again, args);
    std::string text(static_cast<std::size_t>(std::vsnprintf(nullptr, 0, fmt, args)),
                     '\0');
    std::vsnprintf(text.data(), text.size() + 1, fmt, again);
    va_end(again);
    va_end(args);
    return text;
}

// The digits that read back as the number and no more, plain or with an
// exponent, whichever is shorter: 0.1, 1e+20.
std::string shortest(double n, bool single) {
    rmp::detail::ShortestDigits digits = rmp::detail::shortest_digits(n, single);
    // Of the 308 digits of a double there is no need to write one to count them.
    const int exponent = digits.exponent;
    const int plain = exponent < 0     ? digits.digits + 1 - exponent
        : digits.digits > exponent + 1 ? digits.digits + 1
                                       : exponent + 1;
    if (std::cmp_less(digits.scientific.size(), plain))
        return std::move(digits.scientific);
    return digits.plain(n);
}

std::string decimals(double n, bool single, const Spec &spec) {
    const bool sharp = spec.alternate;
    const int precision = spec.precision < 0 ? 6 : spec.precision;
    switch (spec.type) {
        case 'e':
        case 'E':
            return sharp ? printed("%#.*e", precision, n) : printed("%.*e", precision, n);
        case 'f':
        case 'F':
            return sharp ? printed("%#.*f", precision, n) : printed("%.*f", precision, n);
        default:
            break;
    }
    if (sharp && spec.type != '\0') return printed("%#.*g", precision, n);
    std::string text = spec.type != '\0' || spec.precision >= 0
        ? printed("%.*g", precision, n)
        : shortest(n, single);
    // With no letter a # asks for the point and for no zeros after it.
    if (sharp && text.find('.') == std::string::npos)
        text.insert(std::min(text.find('e'), text.size()), 1, '.');
    return text;
}

void put_number(std::string &out, double n, bool single, const Spec &spec) {
    const rmp::detail::CNumbers c_numbers;
    std::string digits = std::isnan(n) ? "nan"
        : std::isinf(n)                ? "inf"
                                       : decimals(std::fabs(n), single, spec);
    if (one_of(spec.type, "EFG"))
        for (char &c : digits)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    pad_number(out, sign_of(std::signbit(n), spec), digits, spec, std::isfinite(n));
}

// ---------------------------------------------------------------------------
// Texts
// ---------------------------------------------------------------------------

// As it is written in code, which is how a list has its texts: ["a", "b"].
std::string quoted(std::string_view text, char quote) {
    std::string out(1, quote);
    for (std::size_t at = 0; at < text.size();) {
        const Letter letter = letter_at(text, at);
        at += letter.bytes.size();
        const std::uint32_t code = letter.code;
        if (!letter.valid) {
            out += printed("\\x{%x}", code);
        } else if (code == '\t') {
            out += "\\t";
        } else if (code == '\n') {
            out += "\\n";
        } else if (code == '\r') {
            out += "\\r";
        } else if (code == static_cast<unsigned char>(quote) || code == '\\') {
            (out += '\\') += letter.bytes;
        } else if (code < 0x20 || (code >= 0x7F && code < 0xA0)) {
            out += printed("\\u{%x}", code);
        } else {
            out += letter.bytes;
        }
    }
    return out += quote;
}

void put_text(std::string &out, std::string_view text, const Spec &spec) {
    const std::string in_quotes = spec.type == '?' ? quoted(text, '"') : std::string();
    if (spec.type == '?') text = in_quotes;
    pad(out, spec.precision >= 0 ? cut(text, spec.precision) : text, spec, '<');
}

// ---------------------------------------------------------------------------
// One argument
// ---------------------------------------------------------------------------

void put_arg(std::string &out, const Arg &arg,
             const Spec &spec); // a list has more of them

// The numbers of a Vector2, a Rectangle or a Color: (1, 2).
void put_numbers(std::string &out, const Arg &arg, const Spec &spec) {
    out += '(';
    for (std::size_t i = 0; i < arg.items.size(); ++i) {
        if (i > 0) out += ", ";
        put_arg(out, arg.items[i], spec);
    }
    out += ')';
}

void put_list(std::string &out, const Arg &arg, const Spec &spec) {
    std::string all;
    for (const Arg &item : arg.items) {
        if (!all.empty()) all += ", ";
        Spec each;
        if (spec.has_item) {
            Reader reader{ .text = spec.item };
            each = reader.spec(item.kind == Kind::LIST);
        } else if (item.kind == Kind::TEXT || item.kind == Kind::CHAR) {
            each.type = '?';
        }
        put_arg(all, item, each);
    }
    pad(out, spec.type == 'n' ? all : "[" + all + "]", spec, '<');
}

void put_letter(std::string &out, char c, const Spec &spec) {
    const std::string letter(1, c);
    pad(out, spec.type == '?' ? quoted(letter, '\'') : letter, spec, '<');
}

// The bits of a signed number: past the largest, it is one below zero.
void put_signed(std::string &out, std::uint64_t bits, const Spec &spec) {
    const bool negative = bits > INT64_MAX;
    put_whole(out, negative ? 0 - bits : bits, negative, spec);
}

void put_arg(std::string &out, const Arg &arg, const Spec &spec) {
    const bool as_number = one_of(spec.type, "bBdoxX");
    switch (arg.kind) {
        case Kind::BOOL:
            if (as_number)
                put_whole(out, arg.whole, false, spec);
            else
                put_text(out, arg.whole != 0 ? "true" : "false", spec);
            break;
        case Kind::CHAR:
            if (as_number)
                put_whole(out, arg.whole, false, spec);
            else
                put_letter(out, static_cast<char>(arg.whole), spec);
            break;
        case Kind::INT:
            put_signed(out, arg.whole, spec);
            break;
        case Kind::UINT:
            put_whole(out, arg.whole, false, spec);
            break;
        case Kind::FLOAT:
        case Kind::DOUBLE:
            put_number(out, arg.number, arg.kind == Kind::FLOAT, spec);
            break;
        case Kind::TEXT:
            put_text(out, arg.text.data() != nullptr ? arg.text : arg.own, spec);
            break;
        case Kind::POINTER: {
            std::string address;
            put_whole(address, arg.whole, false, { .alternate = true, .type = 'x' });
            pad(out, address, spec, '>');
            break;
        }
        case Kind::FLOATS:
        case Kind::BYTES:
            put_numbers(out, arg, spec);
            break;
        case Kind::LIST:
            put_list(out, arg, spec);
            break;
    }
}

// A width or a precision that is another argument.
int size_from(std::span<const Arg> args, int from, int otherwise) {
    if (std::cmp_greater_equal(from, args.size())) return otherwise;
    const std::uint64_t size = args[static_cast<std::size_t>(from)].whole;
    // std::format throws at a negative one, which is this big here.
    return size <= 99'999 ? static_cast<int>(size) : otherwise;
}

} // namespace

std::string filled(std::string_view format, std::span<const Arg> args) {
    std::string out;
    Reader reader{ .text = format };
    while (reader.at < format.size()) {
        const std::size_t from = reader.at;
        while (reader.at < format.size() && reader.peek() != '{' && reader.peek() != '}')
            ++reader.at;
        out += format.substr(from, reader.at - from);
        if (reader.at >= format.size()) break;
        const char brace = reader.peek();
        ++reader.at;
        if (reader.take(brace)) {
            out += brace;
            continue;
        }
        if (brace == '}') continue;
        const auto at = static_cast<std::size_t>(reader.argument());
        const Arg none{ .kind = Kind::TEXT };
        const Arg &arg = at < args.size() ? args[at] : none;
        Spec spec;
        if (reader.take(':')) spec = reader.spec(arg.kind == Kind::LIST);
        if (spec.width_from >= 0) spec.width = size_from(args, spec.width_from, 0);
        if (spec.precision_from >= 0)
            spec.precision = size_from(args, spec.precision_from, -1);
        if (!reader.take('}')) break;
        put_arg(out, arg, spec);
    }
    return out;
}

std::string written(const Arg &value) {
    std::string out;
    put_arg(out, value, {});
    return out;
}

void wrong_format(std::string_view why) {
    RMP_REPORT_ONCE_KEYED(why, "UTILS: %.*s", static_cast<int>(why.size()), why.data());
}

void put(Place place, const std::string &text) {
#if defined(__ANDROID__)
    // Nobody reads what an app prints: logcat is its console.
    __android_log_write(place == Place::ERROR_LINE ? ANDROID_LOG_ERROR : ANDROID_LOG_INFO,
                        RMP_PROJECT_NAME, text.c_str());
#else
    if (place == Place::ERROR_LINE) {
        std::fprintf(stderr, "%s\n", text.c_str());
    } else if (place == Place::OUT_LINE) {
        std::printf("%s\n", text.c_str());
    } else {
        std::printf("%s", text.c_str());
    }
#endif
}

void put(TraceLogLevel level, const std::string &text) {
    TraceLog(level, "%s", text.c_str());
}

} // namespace rmp::utils::detail
