#pragma once
// ---------------------------------------------------------------------------
// Private to src/rmp/. Numbers as text, in the "C" numeric locale whatever the
// game set: read and written by the JSON readers (json_internal.h, which
// includes this), and written by rmp::Text and the Yarn machine. Nothing here
// names cJSON, so the host tool rmp_yarnc compiles it too.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

namespace rmp::detail {

// Numbers go through printf and strtod, and both follow the C library's
// LC_NUMERIC: a game that sets a German locale for its interface would write
// 0,5 -- which is not JSON -- and fail to read 0.5. For the length of one
// conversion, and only when the current locale does not already use '.', the
// numeric locale is "C". (cJSON's own ENABLE_LOCALES was the first attempt; it
// takes one byte of the decimal point, and Pashto's is two.) setlocale() is
// process-wide: JSON read while another thread formats numbers can disturb it
// for those microseconds, which is the price of not touching cJSON.
class CNumbers {
public:
    CNumbers() {
        if (std::localeconv()->decimal_point != nullptr &&
            std::string_view(std::localeconv()->decimal_point) == ".")
            return;
        _saved = std::setlocale(LC_NUMERIC, nullptr) != nullptr
            ? std::setlocale(LC_NUMERIC, nullptr)
            : "C";
        _switched = std::setlocale(LC_NUMERIC, "C") != nullptr;
    }
    ~CNumbers() {
        if (_switched) std::setlocale(LC_NUMERIC, _saved.c_str());
    }
    CNumbers(const CNumbers &) = delete;
    CNumbers &operator=(const CNumbers &) = delete;

private:
    std::string _saved;
    bool _switched = false;
};

// A whole number that is all of `text`: digits, a - before them if T takes one,
// every one of them used, and in range for T. from_chars and not sscanf or
// strtol: those take "+1", " 1" and "1x", and say nothing when it does not fit.
template <class T> bool whole_number(std::string_view text, int base, T &out) {
    const std::from_chars_result read = std::from_chars(
        std::to_address(text.begin()), std::to_address(text.end()), out, base);
    return read.ec == std::errc() && read.ptr == std::to_address(text.end());
}

// The fewest significant digits that read back as exactly a number -- as a
// float when `single` -- in the "C" numeric locale, which are the ones
// std::to_chars gives. Not to_chars itself: a floating-point to_chars brings
// libc++'s Ryu tables into every static link, and a number in a sentence cost
// the demo game 126 KB of its linux-x64 release (zig's libc++, 1510904 bytes
// against 1384760).
struct ShortestDigits {
    std::string scientific; // 1.25e+01
    int digits = 0; // 3
    int exponent = 0; // 1

    // With no exponent: 12.5. A whole number of more digits than it takes to
    // read it back is written whole, as `n` has them.
    std::string plain(double n) const {
        if (exponent + 1 >= digits) {
            std::string whole(static_cast<std::size_t>(std::max(exponent, 0)) + 3, '\0');
            const int size = std::snprintf(whole.data(), whole.size(), "%.0f", n);
            whole.resize(static_cast<std::size_t>(size));
            return whole;
        }
        std::string out;
        for (const char c : scientific) {
            if (c == 'e') break;
            if (c != '.') out += c;
        }
        const std::size_t sign = n < 0 ? 1 : 0;
        if (exponent < 0) out.insert(sign, static_cast<std::size_t>(-exponent), '0');
        out.insert(sign + 1 + static_cast<std::size_t>(std::max(exponent, 0)), 1, '.');
        return out;
    }
};

// Of a finite number, before anybody lays them out, and under CNumbers.
inline ShortestDigits shortest_digits(double n, bool single) {
    std::array<char, 48> text{};
    const auto reads_back = [&] {
        return single ? std::strtof(text.data(), nullptr) == static_cast<float>(n)
                      : std::strtod(text.data(), nullptr) == n;
    };
    const int most = single ? 9 : 17;
    int digits = 0;
    while (digits < most) {
        ++digits;
        std::snprintf(text.data(), text.size(), "%.*e", digits - 1, n);
        if (reads_back()) break;
        // Above a power of two the numbers are twice as far apart as below it,
        // so the next one up can read back where the nearest does not: 2^90 is
        // 1.2379401e+27 as a float. (After a 9 it is one of fewer digits.)
        const std::string_view tried = text.data();
        char &last = text[tried.find('e') - 1];
        if (last == '9') continue;
        ++last;
        if (reads_back()) break;
    }
    ShortestDigits out{ .scientific = text.data(), .digits = digits };
    const std::string_view scientific = out.scientific;
    if (const std::size_t e = scientific.find('e'); e != std::string::npos) {
        // e+08 or e-05: from_chars takes the minus and not the plus. (An
        // integer from_chars, which brings no tables.)
        const std::size_t from = scientific[e + 1] == '+' ? e + 2 : e + 1;
        const std::string_view said = scientific.substr(from);
        (void)whole_number(said, 10, out.exponent);
    }
    return out;
}

// Those digits laid out as C# lays them out (Yarn's numbers are C#'s): plainly
// while the exponent is from -4 to 6 for a float and to 14 for a double -- 10,
// 0.0001, 1234567 -- and with an exponent past that -- 1e-05, 1.2345679e+08.
inline std::string shortest_number(double n, bool single) {
    const CNumbers c_numbers;
    if (!std::isfinite(n)) {
        std::array<char, 16> text{};
        std::snprintf(text.data(), text.size(), "%g", n);
        return text.data();
    }
    const ShortestDigits shortest = shortest_digits(n, single);
    const int plain_below = single ? 7 : 15;
    if (shortest.exponent >= -4 && shortest.exponent < plain_below)
        return shortest.plain(n);
    return shortest.scientific; // the fewest digits never end in a 0: nothing to trim
}

} // namespace rmp::detail
