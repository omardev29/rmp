// ---------------------------------------------------------------------------
// rmp::Dialogue (src/rmp/dialogue/dialogue.cpp): the public face of the Yarn
// machine -- lines with their speakers, markup and tags, options, commands
// and functions of the game's, variables saved and loaded, a line in another
// language, a program as bytes and back, the embedded table.
// ---------------------------------------------------------------------------

#include "doctest.h"

#include "../src/rmp/dialogue/dialogue_internal.h"
#include "../src/rmp/dialogue/yarn.h"
#include "../src/rmp/text/text_internal.h"

#include <rmp/dialogue.h>
#include <rmp/save.h>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace dd = rmp::dialogue::detail;

constexpr std::string_view SCRIPT = R"(title: Start
tags: intro
---
<<declare $gold = 3>>
Mika: Hello, [b]traveller[/b]! #line:hello #mood:happy
You have {$gold} gold.
<<shake 3>>
<<camera close>>
-> Buy a pie <<if $gold >= 2>> #line:buy
    <<set $gold -= 2>>
    Mika: Enjoy! #line:enjoy
-> Leave
    <<jump Bye>>
Gold left {$gold}, lucky {lucky(7)}
===
title: Bye
---
Mika: Goodbye. #line:bye
===
)";

struct Clean {
    Clean() {
        rmp::lang::detail::reset_for_tests();
        rmp::lang::detail::set_persist(false);
        rmp::lang::detail::set_system_locale_for_tests("en");
        rmp::lang::detail::load_tables({});
    }
    ~Clean() { rmp::lang::detail::reset_for_tests(); }
    Clean(const Clean &) = delete;
    Clean &operator=(const Clean &) = delete;
};

} // namespace

TEST_SUITE("dialogue: rmp::Dialogue") {
    TEST_CASE_FIXTURE(Clean, "an Ink story, converted by tools/ink_to_yarn.py, plays") {
        std::ifstream in(
            std::string(__FILE__).substr(0, std::string(__FILE__).rfind('/')) +
                "/dialogue/ink/story.yarn",
            std::ios::binary);
        const std::string text{ std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>() };
        REQUIRE_FALSE(text.empty());
        rmp::Dialogue d = dd::compile_text(text, "story.yarn");
        for (const std::string &e : d.errors()) MESSAGE(e);
        REQUIRE(d.loaded());
        d.start();
        CHECK(d.line().text == "Welcome to the market.");
        CHECK(d.line().tags == std::vector<std::string>{ "happy" });
        d.advance();
        CHECK(d.line().text == "What will it be? You have 3 gold.");
        d.advance();
        REQUIRE(d.options().size() == 3);
        d.choose(1); // buy a pie
        CHECK(d.line().text == "Enjoy it!");
        d.advance();
        CHECK(d.line().text == "What will it be? You have 1 gold.");
        d.advance();
        CHECK_FALSE(d.options()[1].available); // 1 gold: no pie
        d.choose(0); // ask, once
        d.advance();
        d.advance();
        CHECK_FALSE(d.options()[0].available); // asked already
        d.choose(2);
        CHECK(d.line().text == "Come back for more stories.");
        d.advance();
        CHECK_FALSE(d.running());
    }

    TEST_CASE_FIXTURE(Clean,
                      "a conversation, line by line, with its speaker, markup and tags") {
        rmp::Dialogue d = dd::compile_text(SCRIPT);
        for (const std::string &e : d.errors()) MESSAGE(e);
        REQUIRE(d.loaded());
        CHECK(d.errors().empty());
        CHECK(d.has_node("Bye"));
        CHECK_FALSE(d.has_node("Nowhere"));
        CHECK_FALSE(d.running());
        int shakes = 0;
        d.on_command("shake", [&](std::span<const std::string> args) {
            REQUIRE(args.size() == 1);
            CHECK(args[0] == "3");
            ++shakes;
        });
        d.on_function("lucky",
                      [](rmp::DialogueValue &out, std::span<const rmp::DialogueValue> a) {
                          out = a[0].as_number() == 7;
                      });
        REQUIRE(d.start());
        CHECK(d.running());
        CHECK(d.node() == "Start");
        REQUIRE(d.has_line());
        CHECK(d.line().id == "line:hello");
        CHECK(d.line().speaker == "Mika");
        CHECK(d.line().text == "Hello, traveller!");
        REQUIRE(d.line().markup.size() == 1);
        CHECK(d.line().markup[0].name == "b");
        CHECK(d.line().markup[0].position == 7);
        CHECK(d.line().markup[0].length == 9);
        CHECK(d.line().tags == std::vector<std::string>{ "line:hello", "mood:happy" });
        d.advance();
        CHECK(d.line().speaker.empty());
        CHECK(d.line().text == "You have 3 gold.");
        d.advance();
        // shake was handled by the game; camera was not, and waits.
        CHECK(shakes == 1);
        REQUIRE(d.has_command());
        CHECK(d.command() == "camera close");
        CHECK_FALSE(d.has_line());
        d.advance();
        REQUIRE(d.has_options());
        REQUIRE(d.options().size() == 2);
        CHECK(d.options()[0].text == "Buy a pie");
        CHECK(d.options()[0].available);
        CHECK(d.options()[1].text == "Leave");
        d.choose(0);
        CHECK(d.line().text == "Enjoy!");
        d.advance();
        CHECK(d.line().text == "Gold left 1, lucky True");
        CHECK(d.variable("$gold").as_number() == 1);
        d.advance();
        CHECK_FALSE(d.running());
        CHECK_FALSE(d.has_line());
        CHECK(d.line().text.empty());
        CHECK(d.options().empty());
        CHECK(d.visits("Start") == 1);
    }

    TEST_CASE_FIXTURE(Clean, "numbers in a line are written as C# writes them") {
        // 10 gold came out as "1E+01 gold" when numbers were laid out as %g
        // at their fewest digits.
        rmp::Dialogue d = dd::compile_text("title: Start\n---\n"
                                           "<<declare $gold = 10>>\n"
                                           "{$gold} {$gold * 100} {$gold / 4} {1234567} "
                                           "{123456789} {0.0001} {-0.5}\n===\n");
        REQUIRE(d.loaded());
        d.start();
        REQUIRE(d.has_line());
        CHECK(d.line().text == "10 1000 2.5 1234567 1.2345679E+08 0.0001 -0.5");
    }

    TEST_CASE_FIXTURE(Clean, "a jump, and an option that cannot be chosen") {
        rmp::Dialogue d = dd::compile_text(SCRIPT);
        d.set_variable("$gold", 1);
        d.start();
        while (d.has_line() || d.has_command()) d.advance();
        REQUIRE(d.has_options());
        CHECK_FALSE(d.options()[0].available);
        d.choose(0); // not available: still waiting
        CHECK(d.has_options());
        d.choose(1);
        CHECK(d.line().text == "Goodbye.");
        CHECK(d.node() == "Bye");
        d.advance();
        CHECK_FALSE(d.running());
    }

    TEST_CASE_FIXTURE(Clean, "variables saved and loaded with rmp::Value") {
        rmp::Dialogue d = dd::compile_text(SCRIPT);
        d.set_variable("$gold", 9);
        d.set_variable("$name", std::string("Ana"));
        d.set_variable("$met", true);
        rmp::Value saved;
        d.save(saved);
        CHECK(saved["$gold"].as_float() == 9);
        CHECK(saved["$name"].as_string() == "Ana");
        CHECK(saved["$met"].as_bool());
        rmp::Dialogue other = dd::compile_text(SCRIPT);
        other.load(saved);
        CHECK(other.variable("$gold").as_number() == 9);
        CHECK(other.variable("$name").as_string() == "Ana");
        CHECK(other.variable("$met").as_bool());
    }

    TEST_CASE_FIXTURE(Clean, "a line in another language, by its id") {
        rmp::lang::detail::load_tables(
            { { {},
                "key\tcontext\ten\tes\nline:hello\t\t\tMika: ¡Hola, [b]viajero[/b]!\n"
                "line:buy\t\t\tComprar un pastel\n" } });
        rmp::lang::set("es");
        rmp::Dialogue d = dd::compile_text(SCRIPT);
        d.start();
        CHECK(d.line().speaker == "Mika");
        CHECK(d.line().text == "¡Hola, viajero!");
        CHECK(d.line().markup[0].position == 7);
        d.advance();
        CHECK(d.line().text == "You have 3 gold."); // not in the table: the .yarn's
    }

    TEST_CASE_FIXTURE(Clean, "compile errors say where") {
        rmp::Dialogue d =
            dd::compile_text("title: Start\n---\n<<set $x = >>\n===\n", "bad.yarn");
        CHECK_FALSE(d.loaded());
        REQUIRE_FALSE(d.errors().empty());
        CHECK(d.errors()[0].starts_with("bad.yarn:3:"));
        CHECK_FALSE(d.start());
    }

    TEST_CASE_FIXTURE(Clean,
                      "a program as bytes runs the same, and damaged bytes are refused") {
        const std::vector<rmp::yarn::Source> sources{ { "s.yarn", std::string(SCRIPT) } };
        const rmp::yarn::Compiled c = rmp::yarn::compile(sources);
        REQUIRE(c.ok());
        std::vector<std::uint8_t> bytes = rmp::yarn::to_bytes(c.program);
        rmp::Dialogue d = dd::from_program(bytes);
        REQUIRE(d.loaded());
        d.start();
        CHECK(d.line().text == "Hello, traveller!");
        for (const std::size_t cut :
             { std::size_t{ 0 }, std::size_t{ 7 }, bytes.size() / 2, bytes.size() - 1 }) {
            CHECK_FALSE(rmp::yarn::from_bytes(std::span(bytes).first(cut)).has_value());
        }
        bytes.push_back(0);
        CHECK_FALSE(rmp::yarn::from_bytes(bytes).has_value());
        CHECK_FALSE(dd::from_program(std::span(bytes).first(9)).loaded());
    }

    // Where a size has 32 bits -- the web, armv7 Android, `rmp test bits32` --
    // 0x80000000 nodes of forty bytes at least came to 0 bytes, which fits in
    // any file, and the reader asked for two thousand million of them:
    // std::length_error, in a framework that throws nothing.
    TEST_CASE_FIXTURE(Clean,
                      "a count of more items than the file could hold is refused") {
        for (const std::uint32_t nodes :
             { 0x80000000U, 0x20000000U, 0x1999999AU, 0xFFFFFFFFU, 2U }) {
            std::vector<std::uint8_t> bytes;
            const auto u32 = [&bytes](std::uint32_t v) {
                for (int k = 0; k < 4; ++k) {
                    bytes.push_back(static_cast<std::uint8_t>(v >> (8 * k)));
                }
            };
            u32(0x4E524159); // "YARN"
            u32(1); // the format's version
            u32(nodes);
            bytes.resize(bytes.size() + 40); // room for one node, no more
            CAPTURE(nodes);
            CHECK_FALSE(rmp::yarn::from_bytes(bytes).has_value());
        }
    }

    // A program of one node with that one instruction, written and read back.
    TEST_CASE_FIXTURE(Clean,
                      "a jump out of its node is refused, whichever way it jumps") {
        using rmp::yarn::Op;
        const auto reads = [](Op op, std::int32_t a, std::int32_t b) {
            rmp::yarn::Program p;
            p.nodes.resize(1);
            p.nodes[0].name = "Start";
            p.nodes[0].code.push_back({ .op = op, .a = a, .b = b });
            return rmp::yarn::from_bytes(rmp::yarn::to_bytes(p)).has_value();
        };
        for (const Op op :
             { Op::JUMP_TO, Op::JUMP_IF_FALSE, Op::ADD_OPTION, Op::SHOW_OPTIONS }) {
            CAPTURE(static_cast<int>(op));
            CHECK(reads(op, 0, -1));
            CHECK(reads(op, 1, 0)); // the node's end
            CHECK_FALSE(reads(op, 2, 0));
            CHECK_FALSE(reads(op, -1, 0));
        }
        CHECK(reads(Op::ADD_SALIENCY_CANDIDATE, -1, 0));
        CHECK(reads(Op::ADD_SALIENCY_CANDIDATE, 0, 1));
        CHECK_FALSE(reads(Op::ADD_SALIENCY_CANDIDATE, 0, 2));
        CHECK_FALSE(reads(Op::ADD_SALIENCY_CANDIDATE, 0, -1));
        CHECK(reads(Op::STOP, -1, -1)); // no jump: a number of its own
    }

    TEST_CASE_FIXTURE(Clean,
                      "bytes that are something else, or half of each, are refused") {
        rmp::yarn::Program p;
        p.nodes.resize(1);
        p.nodes[0].name = "Start";
        p.nodes[0].code.push_back({ .op = rmp::yarn::Op::STOP });
        p.lines.push_back({ .id = "line:1", .text = "Hello" });
        p.initial["$gold"] = rmp::yarn::Value{};
        const std::vector<std::uint8_t> bytes = rmp::yarn::to_bytes(p);
        REQUIRE(rmp::yarn::from_bytes(bytes).has_value());
        // Cut anywhere.
        for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
            CAPTURE(cut);
            CHECK_FALSE(rmp::yarn::from_bytes(std::span(bytes).first(cut)).has_value());
        }
        const auto with = [&bytes](std::size_t at, std::uint8_t byte) {
            std::vector<std::uint8_t> other = bytes;
            other[at] = byte;
            return rmp::yarn::from_bytes(other).has_value();
        };
        CHECK_FALSE(with(0, 'X')); // the magic
        CHECK_FALSE(with(4, 99)); // the version
        // The magic, the version, a count, "Start" and its length, no group, a
        // count: and then the instruction, which is none there is.
        CHECK_FALSE(with(12 + 4 + 5 + 4 + 4, 200));
        // The one variable's kind: after its name, before the number, whether it
        // is so, the text's length and how many smart ones there are.
        CHECK_FALSE(with(bytes.size() - 5 * 4, 200));
    }

    TEST_CASE_FIXTURE(Clean,
                      "load_dialogue takes the embedded program by its name first") {
        const std::vector<rmp::yarn::Source> sources{ { "s.yarn", std::string(SCRIPT) } };
        const std::vector<std::uint8_t> bytes =
            rmp::yarn::to_bytes(rmp::yarn::compile(sources).program);
        const std::vector<dd::Embedded> table{ { "talk.yarn", bytes } };
        dd::set_embedded(table);
        rmp::Dialogue d = rmp::assets::load_dialogue("talk.yarn");
        dd::set_embedded({});
        REQUIRE(d.loaded());
        d.start("Bye");
        CHECK(d.line().text == "Goodbye.");
    }

    // An idle game's prices, a tycoon's dice: a script counts in floats, and a chance is an int's.
    TEST_CASE_FIXTURE(
        Clean, "a chance between numbers past what an int holds is one between them") {
        rmp::Dialogue d = rmp::dialogue::detail::compile_text(
            "title: Start\n---\n<<declare $far = 0>>\n<<declare $wide = 0>>\n"
            "<<declare $die = 0>>\n<<declare $none = 0>>\n"
            "<<set $far = random_range(1, 99999999999)>>\n"
            "<<set $wide = random_range(-3000000000, 3000000000)>>\n"
            "<<set $die = dice(1000000000000)>>\n"
            "<<set $none = random_range(5, -99999999999)>>\n"
            "Rolled.\n<<jump Start>>\n===\n",
            "chances.yarn");
        REQUIRE(d.start());
        float highest = 0;
        for (int i = 0; i < 16; ++i) {
            const float far = d.variable("$far").as_number();
            CHECK(far >= 1);
            CHECK(d.variable("$wide").as_number() >= -3000000000.0f);
            CHECK(d.variable("$die").as_number() >= 1);
            CHECK(d.variable("$none").as_number() == 5);
            highest = std::max({ highest, far, d.variable("$die").as_number() });
            d.advance();
        }
        CHECK(highest > 1000);
    }

    TEST_CASE_FIXTURE(Clean, "a file that is not there is an error, not a crash") {
        rmp::Dialogue d = rmp::assets::load_dialogue("no_such_dialogue.yarn");
        CHECK_FALSE(d.loaded());
        REQUIRE(d.errors().size() == 1);
        CHECK_FALSE(d.start());
        d.advance();
        d.choose(0);
        CHECK_FALSE(d.running());
    }

    TEST_CASE_FIXTURE(Clean, "saliency: the first, or the least seen") {
        constexpr std::string_view GROUPS = "title: Start\n---\n=> A\n=> B\n===\n";
        rmp::Dialogue d = dd::compile_text(GROUPS);
        d.set_saliency(rmp::DialogueSaliency::FIRST);
        d.start();
        CHECK(d.line().text == "A");
        d.start();
        CHECK(d.line().text == "A");
        rmp::Dialogue e = dd::compile_text(GROUPS);
        e.set_saliency(rmp::DialogueSaliency::LEAST_SEEN);
        e.start();
        const std::string first = e.line().text;
        e.start();
        CHECK(e.line().text != first);
        e.set_saliency(rmp::DialogueSaliency::BEST);
        e.set_saliency(rmp::DialogueSaliency::RANDOM_LEAST_SEEN);
        e.start();
        CHECK(e.has_line());
    }

    TEST_CASE_FIXTURE(Clean,
                      "a loop with nothing to show stops, said, instead of hanging") {
        rmp::Dialogue jumps =
            dd::compile_text("title: Start\n---\n<<jump Start>>\n===\n");
        jumps.start();
        CHECK_FALSE(jumps.running());
        rmp::Dialogue deep =
            dd::compile_text("title: Start\n---\n<<detour Start>>\n===\n");
        deep.start();
        CHECK_FALSE(deep.running());
        // A detour into itself that has a line goes on, a line at a time.
        rmp::Dialogue fine =
            dd::compile_text("title: Start\n---\nAgain.\n<<detour Start>>\n===\n");
        fine.start();
        for (int i = 0; i < 100; ++i) fine.advance();
        CHECK(fine.has_line());
    }

    TEST_CASE("values convert as Yarn converts them") {
        CHECK(rmp::DialogueValue(2.5).as_string() == "2.5");
        CHECK(rmp::DialogueValue(2).as_string() == "2");
        CHECK(rmp::DialogueValue(true).as_string() == "True");
        CHECK(rmp::DialogueValue("12").as_number() == 12);
        CHECK(rmp::DialogueValue("TRUE").as_bool());
        CHECK_FALSE(rmp::DialogueValue(0.0f).as_bool());
        CHECK(rmp::DialogueValue(false).as_number() == 0);
        CHECK(rmp::DialogueValue(std::string("x")).kind() ==
              rmp::DialogueValue::Kind::STRING);
        const rmp::DialogueMarkup m{ "wave", 0, 3, { { "speed", "2" } } };
        CHECK(m.property("speed") == "2");
        CHECK(m.property("none").empty());
    }
}
