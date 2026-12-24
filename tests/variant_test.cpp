// ---------------------------------------------------------------------------
// Whether these tests were built the way tools/variants_check.sh says they were:
// it runs them with the name of the variant in RMP_TEST_VARIANT. A flag that
// stopped arriving would leave its stage green and running what the unit stage
// already ran.
// ---------------------------------------------------------------------------

#include <doctest.h>

#include <rmp/config.h>

#include <climits>
#include <cstdlib>
#include <string_view>

TEST_SUITE("variants") {
    TEST_CASE("the tests are built as they were asked for") {
        // NOLINTNEXTLINE(concurrency-mt-unsafe,custom-rmp-raw-pointer): nothing writes the environment here
        const char *asked = std::getenv("RMP_TEST_VARIANT");
        const std::string_view variant = asked != nullptr ? asked : "";
#if defined(NDEBUG)
        constexpr bool ASSERTS = false;
#else
        constexpr bool ASSERTS = true;
#endif
#if defined(_GLIBCXX_DEBUG)
        constexpr bool CHECKED = true;
#else
        constexpr bool CHECKED = false;
#endif
        if (variant == "release") {
            CHECK_FALSE(ASSERTS);
            CHECK(RMP_PRODUCTION_BUILD == 1);
        } else if (variant == "strict") {
            CHECK(CHECKED);
            CHECK(CHAR_MIN == 0);
            CHECK(ASSERTS);
        } else {
            CHECK(variant.empty());
        }
    }
}
