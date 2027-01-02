// tests/stack_test.cpp -- src/rmp/app/stack.cpp: the stack running out is said, nothing
// else is called that, and how much a run used is measured.
//
// What ends a program is tests/stack_canary.cpp's, run from here and read: with the
// flags of this binary, so under the sanitizers in a debug build, whose own report has to
// come after our line.

#include "../src/rmp/app/stack.h"
#include "doctest.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

#if !defined(_WIN32)
#include <csignal>
#include <sys/wait.h>
#endif

namespace {

using namespace rmp::app::detail;

#if defined(RMP_STACK_CANARY) && !defined(_WIN32)
struct Run {
    int status = -1;
    std::string out;
};

Run canary(const std::string &how) {
    Run run;
    const std::string command = std::string("'") + RMP_STACK_CANARY + "' " + how + " 2>&1 < /dev/null";
    // NOLINTNEXTLINE(bugprone-command-processor, custom-rmp-raw-pointer): our own binary
    FILE *pipe = popen(command.c_str(), "r");
    REQUIRE(pipe != nullptr);
    std::array<char, 512> chunk{};
    while (std::fgets(chunk.data(), static_cast<int>(chunk.size()), pipe) != nullptr)
        run.out += chunk.data();
    run.status = pclose(pipe);
    return run;
}

std::size_t times_said(const std::string &out) {
    std::size_t times = 0;
    for (std::size_t at = out.find("the stack ran out"); at != std::string::npos;
         at = out.find("the stack ran out", at + 1))
        ++times;
    return times;
}
#endif

[[gnu::noinline]] int use_stack(const int pages) {
    std::array<volatile char, 4096> page{};
    page[static_cast<std::size_t>(pages) % page.size()] = static_cast<char>(pages);
    return pages == 0 ? page[0] : use_stack(pages - 1) + page[1];
}

} // namespace

TEST_SUITE("stack") {
    TEST_CASE("a fault by the stack pointer is the stack having run out") {
        constexpr std::uintptr_t SP = 0x7ffc00000000;
        struct Case {
            std::uintptr_t address;
            std::uintptr_t stack_pointer;
            bool is;
        };
        constexpr std::uintptr_t KB = 1024;
        for (const Case c : {
                 Case{ SP - 8, SP, true }, // a call
                 Case{ SP, SP, true },
                 Case{ SP - 4096, SP, true }, // a probe
                 Case{ SP - 64 * KB, SP, true },
                 Case{ SP - 64 * KB - 1, SP, false },
                 Case{ SP + 32 * KB, SP, true }, // a big local, its room taken in one step
                 Case{ SP + 1024 * KB, SP, true },
                 Case{ SP + 1024 * KB + 1, SP, false },
                 Case{ 0, SP, false }, // a null pointer
                 Case{ 16, SP, false },
                 Case{ 0x5555deadbeef, SP, false }, // somewhere in the heap
                 Case{ std::numeric_limits<std::uintptr_t>::max(), SP, false },
                 // A system that does not say where the stack pointer was says nothing.
                 Case{ 0, 0, false },
                 Case{ 8, 0, false },
                 Case{ SP, 0, false },
                 // By either end of the addresses, and around it nothing wraps.
                 Case{ 0, 100, true },
                 Case{ std::numeric_limits<std::uintptr_t>::max(), 100, false },
                 Case{ 100, std::numeric_limits<std::uintptr_t>::max(), false },
             }) {
            CAPTURE(c.address);
            CAPTURE(c.stack_pointer);
            CHECK(is_overflow(c.address, c.stack_pointer) == c.is);
        }
    }

    TEST_CASE("the line is one line, and says what to do") {
        const std::string said(overflow_notice());
        CHECK(said.find("the stack ran out") != std::string::npos);
        CHECK(said.find("std::vector") != std::string::npos);
        CHECK(said.find('\n') == said.size() - 1);
        // Android's log takes a C string.
        CHECK(overflow_notice().data()[overflow_notice().size()] == '\0');
    }

    TEST_CASE("what a run used is measured") {
        paint_stack();
        const std::size_t little = stack_used();
        CHECK(little < 64 * 1024);
        CHECK(use_stack(40) >= 0);
        const std::size_t after = stack_used();
#if !defined(RMP_SANITIZE)
        // ASan keeps a function's locals in a stack of its own making.
        CHECK(after >= 40 * 4096);
        CHECK(after < 60 * 4096);
#endif
        CHECK(after >= little);
        // It is the deepest since, and not where it is now.
        CHECK(use_stack(2) >= 0);
        CHECK(stack_used() == after);
        // And from the start again.
        paint_stack();
        CHECK(stack_used() <= after);
        CHECK(stack_used() < 64 * 1024);
    }

    TEST_CASE("what is over the painted part is said to be all of it") {
        paint_stack();
        CHECK(use_stack(static_cast<int>(STACK_PAINTED / 4096) + 8) >= 0);
#if !defined(RMP_SANITIZE)
        CHECK(stack_used() == STACK_PAINTED);
#endif
        static_assert(STACK_PAINTED > STACK_LIMIT, "a run over the limit is seen to be");
        paint_stack();
    }

#if !defined(_WIN32)
    TEST_CASE("the alternate stack is lent once, and only where there is none") {
        stack_t before{};
        REQUIRE(sigaltstack(nullptr, &before) == 0);
        const bool had = (before.ss_flags & SS_DISABLE) == 0;
        CHECK(lend_alternate_stack() == !had);
        CHECK_FALSE(lend_alternate_stack());
        stack_t now{};
        REQUIRE(sigaltstack(nullptr, &now) == 0);
        CHECK((now.ss_flags & SS_DISABLE) == 0);
        if (had) return; // ASan's: not ours to take
        take_alternate_stack_back();
        REQUIRE(sigaltstack(nullptr, &now) == 0);
        CHECK((now.ss_flags & SS_DISABLE) != 0);
        CHECK(lend_alternate_stack());
        take_alternate_stack_back();
    }
#endif

#if defined(RMP_STACK_CANARY) && !defined(_WIN32)
    TEST_CASE("a game that runs out of stack says so, once, and still crashes") {
        for (const char *how : { "deep", "array", "thread" }) {
            CAPTURE(how);
            const Run run = canary(how);
            CAPTURE(run.out);
            CHECK(run.status != 0);
            CHECK(times_said(run.out) == 1);
#if defined(RMP_SANITIZE_ADDRESS)
            // ASan's report comes too, after it.
            const std::size_t report = run.out.find("stack-overflow");
            REQUIRE(report != std::string::npos);
            CHECK(run.out.find("the stack ran out") < report);
#endif
        }
    }

    TEST_CASE("another crash is not called that") {
        for (const char *how : { "wild", "sent", "unwatched" }) {
            CAPTURE(how);
            const Run run = canary(how);
            CAPTURE(run.out);
            CHECK(run.status != 0);
            CHECK(times_said(run.out) == 0);
        }
    }
#endif
}
