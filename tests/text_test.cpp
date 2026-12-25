// ---------------------------------------------------------------------------
// rmp::Text and rmp::lang (src/rmp/text/text.cpp): the tables, the lookup and its
// fallbacks, plurals, placeholders, context, the system language.
// ---------------------------------------------------------------------------

#include "doctest.h"

#include "../src/rmp/internal.h" // text_begin_frame(), the resources root
#include "../src/rmp/text/text_internal.h"

#include <rmp/text.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace d = rmp::lang::detail;

constexpr std::string_view WIDE =
    "key\tcontext\ten\tes\tja\n"
    "# a comment\n"
    "Play\t\tPlay\tJugar\tプレイ\n"
    "Open\tdoor\tOpen\tAbrir\t開ける\n"
    "Open\tfile\tOpen\tAbrir archivo\t\n"
    "{count} gem|{count} gems\t\t{count} gem|{count} gems\t{count} "
    "gema|{count} gemas\t{count}個の宝石\n"
    "Score: {score}\t\tScore: {score}\tPuntos: {score}\t\n"
    "language.name\t\tEnglish\tEspañol\t日本語\n";

constexpr std::string_view RUSSIAN =
    "key\tcontext\ttext\n"
    "{count} gem|{count} gems\t\t{count} самоцвет|{count} "
    "самоцвета|{count} самоцветов|{count} самоцвета\n"
    "Play\t\tИграть\n";

struct Tables {
    Tables() {
        d::reset_for_tests();
        d::set_persist(false);
        d::set_system_locale_for_tests("en");
        d::load_tables({ { {}, std::string(WIDE) }, { "ru", std::string(RUSSIAN) } });
    }
    ~Tables() { d::reset_for_tests(); }
    Tables(const Tables &) = delete;
    Tables &operator=(const Tables &) = delete;
};

std::string say(const rmp::Text &t) { return t.str(); }

} // namespace

TEST_SUITE("text: rmp::Text") {
    TEST_CASE_FIXTURE(Tables, "a literal is translated, a runtime string never") {
        rmp::lang::set("es");
        CHECK(say("Play") == "Jugar");
        const std::string runtime = "Play";
        CHECK(say(runtime) == "Play");
        CHECK(say(std::string_view(runtime)) == "Play");
        CHECK_FALSE(rmp::Text(runtime).translated());
        CHECK(rmp::Text("Play").translated());
    }

    TEST_CASE_FIXTURE(Tables, "what the tables lack is shown as written") {
        rmp::lang::set("es");
        CHECK(say("Quit") == "Quit");
    }

    TEST_CASE_FIXTURE(Tables,
                      "es-MX falls back to es, an unknown language to the default") {
        rmp::lang::set("es-MX");
        CHECK(rmp::lang::current() == "es-MX");
        CHECK(say("Play") == "Jugar");
        rmp::lang::set("xx");
        CHECK(say("Play") == "Play");
        // An empty cell (ja for "Open" in a file) falls back too.
        rmp::lang::set("ja");
        CHECK(say(rmp::Text("Open", { .context = "file" })) == "Open");
    }

    TEST_CASE_FIXTURE(Tables, "a context tells two texts with the same words apart") {
        rmp::lang::set("es");
        CHECK(say(rmp::Text("Open", { .context = "door" })) == "Abrir");
        CHECK(say(rmp::Text("Open", { .context = "file" })) == "Abrir archivo");
        CHECK(say("Open") == "Open"); // no context: another row, and none
        CHECK(rmp::Text("Open", { .context = "door" }).id() != rmp::Text("Open").id());
        CHECK(rmp::Text("Open").id() == "Open");
        CHECK(rmp::Text("Open", { .context = "door" }).context() == "door");
        CHECK(rmp::Text("Open").context().empty());
    }

    TEST_CASE_FIXTURE(Tables, "placeholders are filled, and braces doubled are braces") {
        rmp::lang::set("es");
        CHECK(say(rmp::Text("Score: {score}", { { "score", 42 } })) == "Puntos: 42");
        CHECK(say(rmp::Text("{a} and {b}", { { "a", "x" }, { "b", 2.5 } })) ==
              "x and 2.5");
        CHECK(say(rmp::Text("{{literal}} {missing}", { { "a", 1 } })) ==
              "{literal} {missing}");
        const rmp::Text score("Score: {score}", { { "score", 42 } });
        REQUIRE(score.args().size() == 1);
        CHECK(score.args()[0].name() == "score");
        CHECK(score.args()[0].number() == 42);
        CHECK(rmp::Text("Play").args().empty());
        CHECK(rmp::TextArg("n", 1e8).text() == "100000000");
        CHECK(rmp::TextArg("n", 1378324.5).text() == "1378324.5");
        // The id does not change with the value: focus survives a score.
        CHECK(rmp::Text("Score: {score}", { { "score", 1 } }).id() ==
              rmp::Text("Score: {score}", { { "score", 2 } }).id());
    }

    TEST_CASE_FIXTURE(Tables, "plurals: English and Spanish one|other, Japanese other") {
        const auto gems = [](int n) {
            return say(rmp::Text("{count} gem|{count} gems", { { "count", n } }));
        };
        rmp::lang::set("en");
        CHECK(gems(1) == "1 gem");
        CHECK(gems(0) == "0 gems");
        CHECK(gems(5) == "5 gems");
        rmp::lang::set("es");
        CHECK(gems(1) == "1 gema");
        CHECK(gems(2) == "2 gemas");
        rmp::lang::set("ja");
        CHECK(gems(1) == "1個の宝石");
        CHECK(gems(7) == "7個の宝石");
    }

    TEST_CASE_FIXTURE(Tables, "plurals: Russian one|few|many from a file of its own") {
        rmp::lang::set("ru");
        const auto gems = [](int n) {
            return say(rmp::Text("{count} gem|{count} gems", { { "count", n } }));
        };
        CHECK(gems(1) == "1 самоцвет");
        CHECK(gems(21) == "21 самоцвет");
        CHECK(gems(3) == "3 самоцвета");
        CHECK(gems(5) == "5 самоцветов");
        CHECK(gems(11) == "11 самоцветов");
        CHECK(gems(14) == "14 самоцветов");
        CHECK(say("Play") == "Играть");
    }

    TEST_CASE_FIXTURE(Tables, "a | without a number is a character") {
        rmp::lang::set("en");
        CHECK(say(rmp::Text("A|B", { { "x", "y" } })) == "A|B");
        CHECK(say("A|B") == "A|B");
    }

    TEST_CASE_FIXTURE(Tables, "a runtime string with braces is left alone") {
        const std::string runtime = "{not a placeholder}";
        CHECK(say(runtime) == runtime);
    }

    TEST_CASE("a char array is read up to its NUL") {
        // NOLINTNEXTLINE(modernize-avoid-c-arrays): a char array is what this test is about
        const char buffer[16] = "Hi";
        const rmp::Text t(buffer);
        CHECK(t.key() == "Hi");
    }
}

TEST_SUITE("text: rmp::lang") {
    TEST_CASE_FIXTURE(Tables, "a language used puts rmp::lang in the app's frame") {
        // The app calls the tables' reload and hands the UI the language's
        // font through these, and only once the game has used a text: a game
        // that never does links none of rmp::lang.
        rmp::lang::set("es");
        rmp::detail::text_begin_frame();
        CHECK(rmp::lang::current() == "es");
        CHECK(rmp::lang::translate("Play") == "Jugar");
    }

    TEST_CASE_FIXTURE(Tables, "available and name come from the tables") {
        const std::vector<std::string> codes = rmp::lang::available();
        CHECK(codes == std::vector<std::string>{ "en", "es", "ja", "ru" });
        CHECK(rmp::lang::name("es") == "Español");
        CHECK(rmp::lang::name("ja") == "日本語");
        CHECK(rmp::lang::name("ru") == "ru"); // no row in its file
    }

    TEST_CASE("a language's name is in the tables from the first time it is asked for") {
        // Issue #164. name() did not load them: a language menu, which asks before a
        // word of it is translated, showed the code instead -- the first time only.
        namespace fs = std::filesystem;
        std::random_device rd;
        const fs::path dir =
            fs::temp_directory_path() / ("rmp_text_" + std::to_string(rd()));
        fs::create_directories(dir);
        std::ofstream(dir / "lang.tsv", std::ios::binary) << WIDE;
        const std::string root = rmp::assets::detail::resources_root();
        rmp::assets::detail::set_resources_root((dir.string() + "/").c_str());
        d::reset_for_tests();
        d::set_persist(false);
        d::set_system_locale_for_tests("en");
        CHECK(rmp::lang::name("es") == "Español");
        CHECK(rmp::lang::name("ja") == "日本語");
        CHECK(rmp::lang::name("xx") == "xx"); // none of the tables'
        // And so is what there is to choose from.
        d::reset_for_tests();
        d::set_persist(false);
        d::set_system_locale_for_tests("en");
        CHECK(rmp::lang::available() == std::vector<std::string>{ "en", "es", "ja" });
        d::reset_for_tests();
        rmp::assets::detail::set_resources_root(root.c_str());
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    TEST_CASE_FIXTURE(Tables, "translate is what rmp::Text draws") {
        rmp::lang::set("es");
        CHECK(rmp::lang::translate("Play") == "Jugar");
        CHECK(rmp::lang::translate("Open", "door") == "Abrir");
    }

    TEST_CASE_FIXTURE(Tables, "the starting language is the system's") {
        d::reset_for_tests();
        d::set_persist(false);
        d::set_system_locale_for_tests("es_MX.UTF-8");
        d::load_tables({ { {}, std::string(WIDE) } });
        CHECK(rmp::lang::current() == "es-MX");
        CHECK(say("Play") == "Jugar");
    }

    TEST_CASE_FIXTURE(Tables, "no system language is the default") {
        d::set_system_locale_for_tests("C");
        CHECK(d::starting_language() == RMP_LANG_DEFAULT);
    }

    TEST_CASE_FIXTURE(Tables,
                      "a missing text is collected once, with its context, and by a "
                      "debug build alone") {
        rmp::lang::set("es");
        (void)say("Nowhere");
        (void)say("Nowhere");
        (void)say(rmp::Text("Nowhere", { .context = "map" }));
        (void)say("Play"); // in the tables: not collected
        const std::vector<std::string> seen = d::missing_seen();
#if RMP_PRODUCTION_BUILD
        CHECK(seen.empty());
#else
        REQUIRE(seen.size() == 2);
        CHECK(seen[0] == "Nowhere\t");
        CHECK(seen[1] == "Nowhere\tmap");
#endif
    }
}

TEST_SUITE("text: the pieces") {
    TEST_CASE("normalize turns a locale into a code") {
        CHECK(d::normalize("es_MX.UTF-8") == "es-MX");
        CHECK(d::normalize("es-mx") == "es-MX");
        CHECK(d::normalize("de_DE@euro") == "de-DE");
        CHECK(d::normalize("EN") == "en");
        CHECK(d::normalize("zh-hant-tw") == "zh-Hant-TW");
        CHECK(d::normalize("C").empty());
        CHECK(d::normalize("POSIX").empty());
        CHECK(d::normalize("").empty());
        CHECK(d::normalize("x").empty());
        CHECK(d::normalize("e$").empty());
        // A part of four that begins with a digit, as German's spelling reform of 1901 and 1996 is
        // written: only a letter has a capital.
        CHECK(d::normalize("de-1901") == "de-1901");
        CHECK(d::normalize("de_CH-1996") == "de-CH-1996");
        // The first and the last letter of each alphabet, what is just past them, and the longest
        // and shortest a language's code can be.
        CHECK(d::normalize("AZ_az") == "az-AZ");
        CHECK(d::normalize("zu-ZANZ-09") == "zu-Zanz-09");
        CHECK(d::normalize("fil") == "fil");
        CHECK(d::normalize("four").empty());
        for (const std::string_view bad : { "e@", "e[", "e`", "e{", "e/", "e:" }) {
            CAPTURE(bad);
            CHECK(d::normalize(bad).empty());
        }
    }

    TEST_CASE("the fallback chain walks down to the default, each once") {
        CHECK(d::fallback_chain("es-MX", "en") ==
              std::vector<std::string>{ "es-MX", "es", "en" });
        CHECK(d::fallback_chain("en-GB", "en") ==
              std::vector<std::string>{ "en-GB", "en" });
        CHECK(d::fallback_chain("", "en") == std::vector<std::string>{ "en" });
    }

    TEST_CASE("TSV: escapes, comments, CRLF and a byte order mark") {
        const auto rows = d::parse_tsv("\xEF\xBB\xBF"
                                       "a\\tb\tc\\nd\te\\\\f\r\n#skip\n\nlast\\x");
        REQUIRE(rows.size() == 2);
        CHECK(rows[0] == std::vector<std::string>{ "a\tb", "c\nd", "e\\f" });
        CHECK(rows[1] == std::vector<std::string>{ "last\\x" });
        CHECK(d::parse_tsv(d::escape_cell("tab\there\nline\\slash"))[0][0] ==
              "tab\there\nline\\slash");
    }

    TEST_CASE("TSV: a carriage return inside a line is dropped, so a cell reads back") {
        // #38: the reader kept a CR in the middle of a cell, the writer drops
        // every CR, and the cell written back was another cell.
        const auto rows = d::parse_tsv("Open\tdoor\tAbrir\rla\\a\r\r\n\r\n#c\r\n");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0] == std::vector<std::string>{ "Open", "door", "Abrirla\\a" });
        for (const std::string &cell : rows[0]) {
            const auto again = d::parse_tsv(d::escape_cell(cell));
            REQUIRE(again.size() == 1);
            CHECK(again[0] == std::vector<std::string>{ cell });
        }
    }

    TEST_CASE("TSV: a byte order mark inside a line is dropped, so a cell reads back") {
        // fuzz lang_tsv: a cell that began with U+FEFF read back without it
        // once it was the first of a file, where the reader takes the mark
        // away. No mark reaches a cell now, and none is written.
        const auto rows =
            d::parse_tsv("\xEF\xBB\xBFkey\tco\t\xEF\xBB\xBFkey\tJa\xEF\xBB\xBF\n");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0] == std::vector<std::string>{ "key", "co", "key", "Ja" });
        CHECK(d::escape_cell("\xEF\xBB\xBFkey") == "key");
        for (const std::string &cell :
             { std::string("key"), std::string("\xEF\xBB\xBFkey"),
               std::string("a\xEF\xBB\xBF") }) {
            const auto again = d::parse_tsv(d::escape_cell(cell));
            REQUIRE(again.size() == 1);
            CHECK(again[0] == d::parse_tsv(cell)[0]);
        }
    }

    TEST_CASE("TSV: a byte order mark that taking one away makes is dropped too") {
        // "\xEF" + BOM + "\xBB\xBF": with the middle one gone, the bytes either
        // side are a mark of their own, which the search, going on from where
        // it erased, never looked at -- and a cell kept it.
        const std::string nested = "a\xEF\xEF\xBB\xBF\xBB\xBF"
                                   "b";
        const auto rows = d::parse_tsv(nested + "\tx\n");
        REQUIRE(rows.size() == 1);
        CHECK(rows[0] == std::vector<std::string>{ "ab", "x" });
        CHECK(d::escape_cell(nested) == "ab");
        CHECK(d::escape_cell("\xEF\xBB\xEF\xBB\xBF\xBF") == "");
    }

    TEST_CASE("plural rules per language") {
        CHECK(d::plural_count("en") == 2);
        CHECK(d::plural_count("ja") == 1);
        CHECK(d::plural_count("ru") == 4);
        CHECK(d::plural_count("xx") == 0);
        CHECK(d::plural_form("en", 1, true) == 0);
        CHECK(d::plural_form("en", 1.5, false) == 1);
        CHECK(d::plural_form("fr", 0, true) == 0);
        CHECK(d::plural_form("fr", 1.5, false) == 0);
        CHECK(d::plural_form("fr", 2, true) == 1);
        CHECK(d::plural_form("pt-BR", 1, true) == 0);
        CHECK(d::plural_form("pl", 1, true) == 0);
        CHECK(d::plural_form("pl", 22, true) == 1);
        CHECK(d::plural_form("pl", 25, true) == 2);
        CHECK(d::plural_form("pl", 21, true) == 2);
        CHECK(d::plural_form("pl", 1.5, false) == 3);
        CHECK(d::plural_form("cs", 1, true) == 0);
        CHECK(d::plural_form("cs", 3, true) == 1);
        CHECK(d::plural_form("cs", 5, true) == 3);
        CHECK(d::plural_form("cs", 0.5, false) == 2);
        CHECK(d::plural_form("ru", 111, true) == 2);
        CHECK(d::plural_form("ru", 101, true) == 0);
        CHECK(d::plural_form("ru", 2.5, false) == 3);
        CHECK(d::plural_form("xx", 1, true) == -1);
        // An idle game's gold, past what an std::int64_t holds: as many as there can be, and never
        // the one that a conversion with no defined result made of it.
        for (const double gold : { 9223372036854775808.0, 1e19, 1e30, -1e30, 1.7e308 }) {
            CAPTURE(gold);
            CHECK(d::plural_form("fr", gold, true) == 1);
            CHECK(d::plural_form("en", gold, true) == 1);
            CHECK(d::plural_form("ru", gold, true) == 2);
            CHECK(d::plural_form("pl", gold, true) == 2);
            CHECK(d::plural_form("cs", gold, true) == 3);
            CHECK(d::ordinal_category("en", gold) == "other");
        }
        CHECK(d::plural_form("en", std::numeric_limits<double>::quiet_NaN(), false) ==
              -1);
    }

    TEST_CASE("English ordinals: 1st, 2nd and 3rd, and 11th, 12th and 13th") {
        const auto said = [](double n) {
            return std::string(d::ordinal_category("en", n));
        };
        for (const double hundreds : { 0.0, 100.0, 1100.0 }) {
            CAPTURE(hundreds);
            CHECK(said(hundreds + 1) == "one");
            CHECK(said(hundreds + 2) == "two");
            CHECK(said(hundreds + 3) == "few");
            CHECK(said(hundreds + 4) == "other");
            for (const double teen : { 10.0, 11.0, 12.0, 13.0, 14.0 }) {
                CHECK(said(hundreds + teen) == "other");
            }
            CHECK(said(hundreds + 21) == "one");
            CHECK(said(hundreds + 22) == "two");
            CHECK(said(hundreds + 23) == "few");
        }
        CHECK(d::ordinal_category("en-GB", 1) == "one");
        CHECK(d::ordinal_category("es", 1) ==
              "other"); // the only one it knows is English
        CHECK(said(std::numeric_limits<double>::infinity()) == "other");
    }

    TEST_CASE("the names of the forms, and a number that is none of them") {
        struct Row {
            std::string_view code;
            double one, few, many, other;
        };
        const std::vector<Row> rows{ { "ru", 1, 3, 5, 2.5 },
                                     { "uk", 21, 4, 11, 0.5 },
                                     { "pl", 1, 22, 21, 1.5 },
                                     { "cs", 1, 3, 0.5, 5 },
                                     { "sk", 1, 4, 1.5, 11 } };
        for (const auto &row : rows) {
            CAPTURE(row.code);
            const auto name = [&row](double n) {
                return std::string(d::plural_category(row.code, n, n == std::floor(n)));
            };
            CHECK(name(row.one) == "one");
            CHECK(name(row.few) == "few");
            CHECK(name(row.many) == "many");
            CHECK(name(row.other) == "other");
            CHECK(name(std::numeric_limits<double>::quiet_NaN()) == "other");
        }
        CHECK(d::plural_count("sk") == d::plural_count("cs"));
    }

    TEST_CASE("a text with fewer forms than its language has shows the last") {
        const auto shown = [](std::string_view text, double n) {
            return d::format(text, std::vector<rmp::TextArg>{ { "n", n } }, "ru");
        };
        CHECK(shown("{n} one|{n} few", 1) == "1 one");
        CHECK(shown("{n} one|{n} few", 5) == "5 few"); // many, which it has not
        CHECK(shown("{n} one|{n} few|{n} many|{n} other", 5) == "5 many");
        CHECK(shown("{n} one|{n} few|{n} many|{n} other", 2.5) == "2.5 other");
        CHECK(shown("{n} one|{n} other", std::numeric_limits<double>::infinity()) ==
              "inf other");
    }

    TEST_CASE_FIXTURE(
        Tables, "tables with holes: no header, a column of nobody, rows cut short") {
        d::load_tables({ { {},
                           "key\tcontext\ten\t\tes\n"
                           "Play\t\tPlay\tnobody's\tJugar\n"
                           "\t\tno key\t\tsin clave\n"
                           "Quit\n"
                           "Load\t\tLoad\t\tCargar\tone too many\n" },
                         { "fr", "Play\t\tJouer\nQuit\t\t\nLoad\n" },
                         { "de", "key\tcontext\ttext\nPlay\t\tSpielen\n" },
                         { "it", "" } });
        rmp::lang::set("es");
        CHECK(say("Play") == "Jugar");
        CHECK(say("Load") == "Cargar");
        CHECK(say("Quit") == "Quit");
        rmp::lang::set("fr"); // no header: its first line is a text like the rest
        CHECK(say("Play") == "Jouer");
        CHECK(say("Quit") == "Quit");
        CHECK(say("Load") == "Load");
        rmp::lang::set("de");
        CHECK(say("Play") == "Spielen");
        CHECK(say("key") == "key"); // the header is no text
    }

    TEST_CASE("an unknown language takes the last form, other") {
        CHECK(d::format("{n} one|{n} other", std::vector<rmp::TextArg>{ { "n", 1 } },
                        "xx") == "1 other");
    }

    TEST_CASE("numbers are written short and exact") {
        CHECK(rmp::TextArg("n", 3).text() == "3");
        CHECK(rmp::TextArg("n", -7L).text() == "-7");
        CHECK(rmp::TextArg("n", 2.5).text() == "2.5");
        CHECK(rmp::TextArg("n", 0.1f).text() == "0.1");
        CHECK(rmp::TextArg("n", 1e20).text() == "1e+20");
        CHECK(rmp::TextArg("n", 0.00001).text() == "1e-05");
        CHECK(rmp::TextArg("n", std::numeric_limits<double>::infinity()).text() == "inf");
        CHECK(rmp::TextArg("n", -std::numeric_limits<double>::infinity()).text() ==
              "-inf");
        CHECK(rmp::TextArg("n", std::size_t{ 12 }).text() == "12");
        CHECK(rmp::TextArg("s", "word").text() == "word");
        CHECK_FALSE(rmp::TextArg("s", "word").numeric());
    }

    TEST_CASE("an integer is written with every digit it has") {
        // Issue #165. It went through a double, which has 53 bits: 2^53 + 1 coins were
        // written as 2^53 of them.
        constexpr std::int64_t EDGE = std::int64_t{ 1 } << 53;
        for (const std::int64_t n :
             { std::int64_t{ 0 }, std::int64_t{ 1 }, EDGE - 1, EDGE, EDGE + 1, EDGE + 2,
               std::int64_t{ 9007199254741001 },
               std::numeric_limits<std::int64_t>::max() - 1,
               std::numeric_limits<std::int64_t>::max(),
               std::numeric_limits<std::int64_t>::min(),
               std::numeric_limits<std::int64_t>::min() + 1 }) {
            CAPTURE(n);
            CHECK(rmp::TextArg("n", n).text() == std::to_string(n));
            CHECK(rmp::TextArg("n", -(n / 2)).text() == std::to_string(-(n / 2)));
            CHECK(rmp::TextArg("n", n).number() == static_cast<double>(n));
            CHECK(rmp::TextArg("n", n).numeric());
        }
        CHECK(rmp::TextArg("n", std::numeric_limits<std::uint64_t>::max()).text() ==
              "18446744073709551615");
        // Every kind of integer there is, at its ends.
        const auto ends = [](auto zero) {
            using N = decltype(zero);
            CHECK(rmp::TextArg("n", std::numeric_limits<N>::max()).text() ==
                  std::to_string(std::numeric_limits<N>::max()));
            CHECK(rmp::TextArg("n", std::numeric_limits<N>::min()).text() ==
                  std::to_string(std::numeric_limits<N>::min()));
        };
        ends(static_cast<signed char>(0));
        ends(static_cast<unsigned char>(0));
        ends(std::int16_t{ 0 });
        ends(std::uint16_t{ 0 });
        ends(0);
        ends(0U);
        // NOLINTBEGIN(google-runtime-int): a game's own long is the case
        ends(0L);
        ends(0UL);
        ends(0LL);
        ends(0ULL);
        // NOLINTEND(google-runtime-int)
    }

    TEST_CASE_FIXTURE(Tables, "and its plural is the one of those digits") {
        rmp::lang::set("ru");
        const auto of = [](auto n) {
            return rmp::Text("{count} gem|{count} gems", { { "count", n } }).str();
        };
        CHECK(of(991) == "991 самоцвет");
        CHECK(of(std::int64_t{ 9007199254740993 }) == "9007199254740993 самоцвета");
        CHECK(of(std::int64_t{ 9007199254740995 }) == "9007199254740995 самоцветов");
        CHECK(of(std::int64_t{ 9007199254741001 }) == "9007199254741001 самоцвет");
        CHECK(of(std::int64_t{ -9007199254741001 }) == "-9007199254741001 самоцвет");
        CHECK(of(std::uint64_t{ 18446744073709551601U }) ==
              "18446744073709551601 самоцвет");
        CHECK(of(std::uint64_t{ 18446744073709551611U }) ==
              "18446744073709551611 самоцветов"); // eleven is many
        // The same rule by either way in, wherever a double holds the number.
        for (const std::string code :
             { "en", "es", "fr", "ru", "pl", "cs", "ar", "ja", "lt", "ga", "sl", "cy" }) {
            for (std::int64_t n = -210; n <= 210; ++n) {
                CAPTURE(code);
                CAPTURE(n);
                const d::Integer exact{ .magnitude =
                                            static_cast<std::uint64_t>(n < 0 ? -n : n),
                                        .negative = n < 0 };
                CHECK(d::plural_form(code, exact) ==
                      d::plural_form(code, static_cast<double>(n), true));
            }
        }
    }

    TEST_CASE("a font per language, and down the chain") {
        // [lang] fonts is empty in the framework's own .toml.
        CHECK(d::font_for("ja").empty());
    }

    TEST_CASE("a letter is read off the front, and never past the text's end") {
        const auto letters = [](std::string_view text) {
            std::vector<int> all;
            while (!text.empty()) all.push_back(rmp::detail::take_codepoint(text));
            return all;
        };
        CHECK(letters("a\u00F1\u20AC\U0001F680") ==
              std::vector<int>{ 'a', 0xF1, 0x20AC, 0x1F680 });
        // Cut in the middle of the euro: what follows is not part of the text.
        const std::string euro = "\u20AC";
        for (const std::size_t kept : { std::size_t{ 1 }, std::size_t{ 2 } }) {
            const std::vector<int> cut = letters(std::string_view(euro).substr(0, kept));
            CHECK(cut.size() == kept);
            CHECK(cut.front() != 0x20AC);
        }
    }
}
