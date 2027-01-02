// tests/stack_canary.cpp -- a program that runs out of stack, so that
// tests/stack_test.cpp and tools/stack_check.sh can see src/rmp/app/stack.cpp say so
// before the system ends it. That file and this one and nothing else: every platform
// builds it in a second.
//
//     stack_canary HOW
//
//     deep       a recursion with no end
//     array      a recursion whose frames are 32 KB each
//     twice      the same, after watch_stack() was called twice
//     wild       a write to address 16: a crash, and not this one
//     sent       raise(SIGSEGV), or on Windows a write to address 16
//     used N     uses about N bytes of stack, and prints what stack_used() says
//     unwatched  deep, with nobody watching: the control
//
// Every value that decides a crash comes from the command line, so that the compiler
// cannot see it coming.

#include "../src/rmp/app/stack.h"

#include <array>
#include <charconv>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#if defined(_MSC_VER) && !defined(__clang__)
#define RMP_NOT_INLINED __declspec(noinline)
#else
#define RMP_NOT_INLINED [[gnu::noinline]]
#endif

#if defined(__ANDROID__)
// Linked static, so that it runs on the machine that built it: an app's log is a service
// of Android's, and here it is the terminal.
#include <unistd.h>
// NOLINTNEXTLINE(custom-rmp-raw-pointer): liblog's own signature
extern "C" int __android_log_write(int /*priority*/, const char * /*tag*/,
                                   const char *text) {
    const std::string_view said(text);
    return static_cast<int>(write(STDERR_FILENO, said.data(), said.size()));
}
#endif

namespace {

// `limit` is never reached, and the compiler cannot know: the call stays a call.
template <std::size_t BYTES>
RMP_NOT_INLINED int recurse(const int depth, const int limit) {
    std::array<volatile char, BYTES> frame{};
    frame[static_cast<std::size_t>(depth) % BYTES] = static_cast<char>(depth);
    if (depth == limit) return frame[0];
    return recurse<BYTES>(depth + 1, limit) + frame[BYTES - 1];
}

RMP_NOT_INLINED void write_to(const std::uintptr_t address) {
    // NOLINTNEXTLINE(performance-no-int-to-ptr,cppcoreguidelines-pro-type-reinterpret-cast,custom-rmp-raw-pointer): the crash
    int *volatile target = reinterpret_cast<int *>(address);
    *target = 1;
}

int number(const std::string_view text) {
    int value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

#if !defined(_WIN32)
// NOLINTNEXTLINE(custom-rmp-raw-pointer,misc-const-correctness): the signature sigaction() calls
void tell(int /*signal*/, siginfo_t *info, void * /*context*/) {
    std::printf("sent: code=%d address=%p\n", info->si_code, info->si_addr);
    std::fflush(stdout);
}

// How this system tells a signal somebody sent, for whoever reads that it was taken for
// something else: each has its own way.
void what_the_system_says() {
    struct sigaction ours{};
    struct sigaction watching{};
    ours.sa_sigaction = tell;
    ours.sa_flags = SA_SIGINFO;
    sigemptyset(&ours.sa_mask);
    sigaction(SIGSEGV, &ours, &watching);
    std::raise(SIGSEGV);
    sigaction(SIGSEGV, &watching, nullptr);
}
#endif

} // namespace

// NOLINTNEXTLINE(custom-rmp-raw-pointer,misc-const-correctness): main's own signature
int main(int argc, char **argv) {
    if (argc < 2) {
        std::fputs("usage: stack_canary deep|array|twice|wild|sent|used N|unwatched\n",
                   stderr);
        return 2;
    }
    const std::string_view how = argv[1];
    // No core file of a crash made on purpose, and no way for the compiler to know.
    const int never = argc > 2 && how != "used" ? number(argv[2]) : -1;
    if (how != "unwatched") rmp::app::detail::watch_stack();
    if (how == "twice") rmp::app::detail::watch_stack();

    if (how == "deep" || how == "twice" || how == "unwatched")
        return recurse<256>(0, never);
    if (how == "array") return recurse<32768>(0, never);
    if (how == "wild") {
        write_to(static_cast<std::uintptr_t>(argc) * 8);
        return 0;
    }
    if (how == "sent") {
#if defined(_WIN32)
        write_to(static_cast<std::uintptr_t>(argc) * 8);
#else
        what_the_system_says();
        std::raise(SIGSEGV);
#endif
        return 0;
    }
    if (how == "used" && argc > 2) {
        const int bytes = number(argv[2]);
        rmp::app::detail::paint_stack();
        const int kept = recurse<1024>(0, bytes / 1024);
#if defined(RMP_SANITIZE)
        std::puts("sanitized");
#endif
        std::printf("used=%zu asked=%d kept=%d\n", rmp::app::detail::stack_used(), bytes,
                    kept);
        return 0;
    }
    return 2;
}
