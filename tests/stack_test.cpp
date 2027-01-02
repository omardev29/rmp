// tests/stack_test.cpp -- src/rmp/app/stack.cpp: the stack running out is said, nothing
// else is called that, and how much a run used is measured.
//
// What ends a program is tests/stack_canary.cpp's, run from here and read: with the
// flags of this binary, so under the sanitizers in a debug build, whose own report has to
// come after our line.

#include "../src/rmp/app/stack.h"
#include "../src/rmp/internal.h"
#include "doctest.h"

#include <raylib.h>

#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

#if !defined(_WIN32)
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__linux__)
#include <ucontext.h>
#endif
#endif

namespace {

using rmp::app::detail::is_overflow;
using rmp::app::detail::lend_alternate_stack;
using rmp::app::detail::overflow_notice;
using rmp::app::detail::paint_stack;
using rmp::app::detail::say_stack;
using rmp::app::detail::STACK_LIMIT;
using rmp::app::detail::STACK_PAINTED;
using rmp::app::detail::stack_size;
using rmp::app::detail::stack_used;
using rmp::app::detail::take_alternate_stack_back;
using rmp::app::detail::watch_stack;

#if defined(RMP_STACK_CANARY) && !defined(_WIN32)
struct Run {
    int status = -1;
    std::string out;
};

Run canary(const std::string &how) {
    Run run;
    const std::string command =
        std::string("'") + RMP_STACK_CANARY + "' " + how + " 2>&1 < /dev/null";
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

#if defined(__linux__) && defined(__x86_64__)
int signals_seen = 0;
void seen(int /*signal*/) { ++signals_seen; }

// Ours in front of a handler that counts, and everything as it was afterwards. What it
// writes to the terminal goes to a file.
struct Watched {
    Watched() {
        signals_seen = 0;
        struct sigaction counting{};
        counting.sa_handler = seen;
        sigaction(SIGSEGV, &counting, &before);
        watch_stack();
        sigaction(SIGSEGV, nullptr, &ours);
        std::fflush(stderr);
        terminal = dup(STDERR_FILENO);
        const int file = open(path.c_str(), O_CREAT | O_TRUNC | O_WRONLY, 0600);
        REQUIRE(file >= 0);
        dup2(file, STDERR_FILENO);
        close(file);
    }
    ~Watched() {
        dup2(terminal, STDERR_FILENO);
        close(terminal);
        sigaction(SIGSEGV, &before, nullptr);
        std::remove(path.c_str());
    }
    Watched(const Watched &) = delete;
    Watched &operator=(const Watched &) = delete;
    Watched(Watched &&) = delete;
    Watched &operator=(Watched &&) = delete;

    // A fault of an instruction at `address`, as the kernel tells it.
    void fault(const std::uintptr_t address, const int code = SEGV_MAPERR) const {
        siginfo_t info{};
        info.si_code = code;
        // NOLINTNEXTLINE(performance-no-int-to-ptr): an address, which nobody follows
        info.si_addr = reinterpret_cast<void *>(address);
        ucontext_t context{};
        context.uc_mcontext.gregs[REG_RSP] = static_cast<greg_t>(SP);
        ours.sa_sigaction(SIGSEGV, &info, &context);
    }
    [[nodiscard]] std::string said() const {
        // NOLINTNEXTLINE(cppcoreguidelines-owning-memory,custom-rmp-raw-pointer): closed below
        FILE *file = std::fopen(path.c_str(), "r");
        REQUIRE(file != nullptr);
        std::array<char, 1024> text{};
        const std::size_t size = std::fread(text.data(), 1, text.size(), file);
        std::fclose(file); // NOLINT(cppcoreguidelines-owning-memory)
        return { text.data(), size };
    }
    [[nodiscard]] static bool gone() {
        struct sigaction now{};
        sigaction(SIGSEGV, nullptr, &now);
        return now.sa_handler == seen;
    }

    static constexpr std::uintptr_t SP = 0x7ffc00000000;
    struct sigaction before{};
    struct sigaction ours{};
    int terminal = -1;
    std::string path = "/tmp/rmp_stack_" + std::to_string(getpid());
};
#endif

} // namespace

TEST_SUITE("stack") {
#if defined(__linux__) && defined(__x86_64__)
    TEST_CASE_FIXTURE(Watched, "a fault by the stack is said, and is whoever's had it") {
        fault(SP - 64);
        CHECK(said() == overflow_notice());
        CHECK(gone()); // the instruction faults again, and then it is theirs
        CHECK(signals_seen == 0);
    }

    TEST_CASE_FIXTURE(Watched, "a fault elsewhere says nothing, and is theirs too") {
        fault(16);
        CHECK(said().empty());
        CHECK(gone());
        CHECK(signals_seen == 0);
    }

    TEST_CASE_FIXTURE(Watched, "a signal somebody sent is sent on, and says nothing") {
        for (const int code : std::array<int, 5>{ SI_USER, SI_QUEUE, SI_TKILL, 0, -60 }) {
            CAPTURE(code);
            const int before_it = signals_seen;
            watch_stack();
            fault(SP - 64, code); // whatever address it has
            CHECK(said().empty());
            CHECK(signals_seen == before_it + 1);
            CHECK(gone());
        }
        // Really sent: the same, by the kernel's hand.
        watch_stack();
        CHECK_FALSE(gone());
        const int before_it = signals_seen;
        CHECK(std::raise(SIGSEGV) == 0);
        CHECK(signals_seen == before_it + 1);
        CHECK(said().empty());
    }

    TEST_CASE_FIXTURE(Watched, "a handler with nothing to go by says nothing") {
        ours.sa_sigaction(SIGSEGV, nullptr, nullptr);
        CHECK(said().empty());
        CHECK(signals_seen == 1);
        watch_stack();
        siginfo_t info{};
        info.si_code = SEGV_MAPERR;
        ours.sa_sigaction(SIGSEGV, &info, nullptr);
        CHECK(said().empty());
        CHECK(signals_seen == 1);
    }

    TEST_CASE_FIXTURE(Watched, "watched again and again, it never stands behind itself") {
        for (int i = 0; i < 3; ++i) {
            watch_stack();
            fault(SP - 64);
            CHECK(gone());
            struct sigaction bus{};
            sigaction(SIGBUS, nullptr, &bus);
            watch_stack();
            watch_stack();
        }
        fault(SP - 64);
        CHECK(gone());
        CHECK(signals_seen == 0);
    }

    TEST_CASE("how much stack there is") {
        struct rlimit before{};
        REQUIRE(getrlimit(RLIMIT_STACK, &before) == 0);
        struct rlimit now = before;
        now.rlim_cur = rlim_t{ 4096 } * 1024;
        REQUIRE(setrlimit(RLIMIT_STACK, &now) == 0);
        CHECK(stack_size() == std::size_t{ 4096 } * 1024);
        setrlimit(RLIMIT_STACK, &before);
        if (before.rlim_cur == RLIM_INFINITY) CHECK(stack_size() == 0);
    }
#endif

    TEST_CASE("the run's line about its stack, and its word on it") {
        static std::string heard;
        // NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's TraceLogCallback, a C signature
        SetTraceLogCallback([](const int level, const char *text, va_list args) {
            std::array<char, 512> line{};
            std::vsnprintf(line.data(), line.size(), text, args);
            heard =
                (level == LOG_ERROR ? "ERROR: " : "INFO: ") + std::string(line.data());
        });
        CHECK(say_stack(0));
        CHECK(heard == "INFO: RAY_TEST_STACK_OK used=0 limit=262144");
        CHECK(say_stack(STACK_LIMIT));
        CHECK(heard == "INFO: RAY_TEST_STACK_OK used=262144 limit=262144");
        CHECK_FALSE(say_stack(STACK_LIMIT + 1));
        CHECK(heard.starts_with("ERROR: RAY_TEST_STACK_FAIL used=262145 limit=262144: "));
        SetTraceLogCallback(nullptr);
    }

    TEST_CASE("a fault by the stack pointer is the stack having run out") {
        constexpr auto SP = static_cast<std::uintptr_t>(
            sizeof(std::uintptr_t) == 8 ? 0x7ffc00000000ULL : 0xbffc0000ULL);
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
                 Case{ SP + 32 * KB, SP,
                       true }, // a big local, its room taken in one step
                 Case{ SP + 1024 * KB, SP, true },
                 Case{ SP + 1024 * KB + 1, SP, false },
                 Case{ 0, SP, false }, // a null pointer
                 Case{ 16, SP, false },
                 Case{ static_cast<std::uintptr_t>(0x5555deadbeefULL), SP,
                       false }, // somewhere in the heap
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
        // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): that it ends is the question
        CHECK(std::string(overflow_notice().data()) == said);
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
        for (const std::string how : { "deep", "array", "twice" }) {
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
        for (const std::string how : { "wild", "sent", "unwatched" }) {
            CAPTURE(how);
            const Run run = canary(how);
            CAPTURE(run.out);
            CHECK(run.status != 0);
            CHECK(times_said(run.out) == 0);
        }
    }
#endif
}
