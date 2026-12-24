// Languages, and the plural of a number.
#include "prove.h"
#include "rmp/text/text.cpp"

namespace {
// Any text of up to N bytes.
template <std::size_t N> std::string_view any_text(char (&held)[N]) {
    for (char &c : held) c = any<char>();
    return std::string_view(static_cast<const char *>(held), any_of<std::size_t>(0, N));
}
} // namespace

// Whatever the system says its language is, what comes out is a code or nothing: letters, digits and
// the '-' between its parts.
// PROVES src/rmp/text/text.cpp: normalize
// WITH TEXT 12 UNWIND 14
// BREAKS src/rmp/text/text.cpp: `if (!first && part.size() == 4 && part[0] >= 'a' && part[0] <= 'z') {` -> `if (!first && part.size() == 4) {`
void prove_a_language_code_is_letters_and_digits() {
    char said[8] = { 'd', 'e', any<bool>() ? '-' : '_' };
    for (std::size_t i = 3; i < 8; ++i) said[i] = any<char>();
    const std::string code = rmp::lang::detail::normalize(
        std::string_view(static_cast<const char *>(said), any_of<std::size_t>(0, 8)));
    for (std::size_t i = 0; i < code.size(); ++i) {
        const char c = code[i];
        RMP_HOLDS((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') ||
                      (c == '-' && i > 0 && i + 1 < code.size()),
                  "a letter, a digit or the '-' between two parts");
    }
}

// Which form a number takes is one the language has, or -1 for a language nobody taught it.
// PROVES src/rmp/text/text.cpp: whole, rule_of, few_slavic, plural_form, plural_count, plural_category
// WITH TEXT 12 UNWIND 34
// BREAKS src/rmp/text/text.cpp: `const std::int64_t i = size < END ? static_cast<std::int64_t>(size)` -> `const std::int64_t i = size <= END ? static_cast<std::int64_t>(size)`
void prove_a_plural_form_is_one_the_language_has() {
    char said[2];
    for (char &c : said) c = any<char>();
    const std::string_view code(static_cast<const char *>(said), 2);
    const int form = rmp::lang::detail::plural_form(code, any<double>(), any<bool>());
    const int forms = rmp::lang::detail::plural_count(code);
    RMP_HOLDS(form >= -1 && form < (forms > 0 ? forms : 1), "a form of the language");
    RMP_HOLDS(
        !rmp::lang::detail::plural_category(code, any<double>(), any<bool>()).empty(),
        "a name for it");
}

// An integer the game counts with goes in whole: whichever of its 64 bits are set, they are what is
// written and what the plural is looked up with. Another number is none.
// PROVES src/rmp/text/text_internal.h: integer
// WITH TEXT 8 UNWIND 10
// BREAKS src/rmp/text/text_internal.h: `return Integer{ arg.magnitude(), arg.negative() };` -> `return Integer{ arg.magnitude(), false };`
// BREAKS include/rmp/text.h: `return below_zero(value) ? 0 - static_cast<std::uint64_t>(value)` -> `return below_zero(value) ? static_cast<std::uint64_t>(value)`
void prove_an_integer_keeps_every_bit() {
    using rmp::lang::detail::ArgAccess;
    const auto n = any<std::int64_t>();
    const auto kept = ArgAccess::integer(rmp::TextArg("n", n));
    RMP_HOLDS(kept.has_value() && kept->negative == (n < 0), "an integer, with its sign");
    const std::uint64_t back = kept->negative ? 0 - kept->magnitude : kept->magnitude;
    RMP_HOLDS(back == static_cast<std::uint64_t>(n), "every bit of it");
    const auto count = any<std::uint64_t>();
    const auto counted = ArgAccess::integer(rmp::TextArg("n", count));
    RMP_HOLDS(counted.has_value() && !counted->negative && counted->magnitude == count,
              "and of one that has no sign");
    RMP_HOLDS(!ArgAccess::integer(rmp::TextArg("n", any<double>())).has_value(),
              "another number is not one");
}
