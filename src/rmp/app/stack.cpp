// ---------------------------------------------------------------------------
// The stack: its end, said when a game gets there, on every platform, in a release and
// in a debug build; and how much of it a run used, for CI.
//
// A function that calls itself without end, or a big array inside one, runs past
// the end of the stack. What the player sees is the game gone; what the developer
// sees is "Segmentation fault", which is what every other crash says. So the one
// case that has a name is told apart, and its line goes to the log before the
// system does what it was going to do: nothing is caught, a crash is still a
// crash, with its core dump, its status and ASan's report.
//
//   Linux, macOS, iOS, Android, the BSDs   the page after the stack is not there,
//            and touching it is a SIGSEGV or a SIGBUS. The handler runs on an
//            alternate stack, for there is none left on the real one.
//   Windows  an exception with a name of its own, EXCEPTION_STACK_OVERFLOW.
//   the web  has neither: past the end of the stack is the game's own memory, and
//            a release went on over it in silence. There it is Emscripten's own
//            check, which CMakeLists.txt links ([web] stack in rmp.toml) and
//            cmake/web/rmp_web.js puts in our words. Nothing of this file.
//
// It is the calling thread's stack that is watched, the game's. A thread the game
// makes has a small stack of its own and no alternate one, but on Android, where the
// system gives one to every thread: elsewhere its overflow is the crash it always was.
//
// CRITICAL: what runs inside the handler may call only what a signal handler can:
// write, sigaction, raise. No TraceLog, no std::string, no memory.
// ---------------------------------------------------------------------------

#include "stack.h"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <span>

#if defined(__EMSCRIPTEN__)
#define RMP_STACK_WATCH_NONE
#elif defined(_WIN32)
#define RMP_STACK_WATCH_WINDOWS
#else
#define RMP_STACK_WATCH_SIGNALS
#endif

#if defined(RMP_STACK_WATCH_SIGNALS)
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/ucontext.h> // and not <ucontext.h>, whose functions it calls deprecated
#elif !defined(__OpenBSD__)
#include <ucontext.h>
#endif
#if defined(__ANDROID__)
#include <android/log.h>
#endif
#endif

#if defined(RMP_STACK_WATCH_WINDOWS)
// Declared by hand, as src/rmp/save/save.cpp does and for its reason: <windows.h>
// does not compile next to raylib.h, which a precompiled header may have brought.
// NOLINTBEGIN(custom-rmp-raw-pointer): Win32's own signatures
extern "C" {
__declspec(dllimport) void *__stdcall
AddVectoredExceptionHandler(unsigned long First,
                            long(__stdcall *Handler)(struct _EXCEPTION_POINTERS *));
__declspec(dllimport) int __stdcall
SetThreadStackGuarantee(unsigned long *StackSizeInBytes);
__declspec(dllimport) void __stdcall
GetCurrentThreadStackLimits(std::uintptr_t *LowLimit, std::uintptr_t *HighLimit);
__declspec(dllimport) void *__stdcall GetStdHandle(unsigned long nStdHandle);
__declspec(dllimport) int __stdcall WriteFile(void *hFile, const void *lpBuffer,
                                              unsigned long nNumberOfBytesToWrite,
                                              unsigned long *lpNumberOfBytesWritten,
                                              struct _OVERLAPPED *lpOverlapped);
__declspec(dllimport) void __stdcall OutputDebugStringA(const char *lpOutputString);
}
// NOLINTEND(custom-rmp-raw-pointer)
#endif

namespace rmp::app::detail {

namespace {

constexpr std::string_view NOTICE =
    "FATAL: APP: the stack ran out. A function calls itself without end, or a big "
    "array is a local of one: a std::vector keeps its own on the heap.\n";

} // namespace

std::string_view overflow_notice() { return NOTICE; }

#if defined(RMP_STACK_WATCH_SIGNALS)

namespace {

constexpr std::array FAULTS{ SIGSEGV, SIGBUS };

// Far more than the handler needs, and than the largest signal frame a machine pushes
// (arm64's with SVE).
constexpr std::size_t ALTERNATE_STACK_SIZE = std::size_t{ 64 } * 1024;

// All zeros and on its own, so that it is .bss and costs the file nothing. On a page's
// edge: OpenBSD turns whole pages of it into stack.
struct AlternateStack {
    alignas(4096) std::array<std::byte, ALTERNATE_STACK_SIZE> bytes{};
};

AlternateStack alternate;

// The handlers ours stands in front of. Written before it is installed, only read after.
struct Watch {
    std::array<struct sigaction, FAULTS.size()> previous{};
    bool set = false; // ours is in place: it goes at the first fault
};

Watch watch;

// The stack pointer where the fault was. Every system keeps it in a place of its own;
// 0 on one that is not here, and then nothing is said.
// NOLINTNEXTLINE(custom-rmp-raw-pointer): what a signal handler is given
std::uintptr_t stack_pointer_of(const void *context) {
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): as above
    [[maybe_unused]] const auto *at = static_cast<const ucontext_t *>(context);
#if defined(__APPLE__) && (defined(__arm64__) || defined(__aarch64__))
    return static_cast<std::uintptr_t>(
        __darwin_arm_thread_state64_get_sp(at->uc_mcontext->__ss));
#elif defined(__APPLE__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(at->uc_mcontext->__ss.__rsp);
#elif defined(__FreeBSD__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(at->uc_mcontext.mc_rsp);
#elif defined(__FreeBSD__) && defined(__aarch64__)
    return static_cast<std::uintptr_t>(at->uc_mcontext.mc_gpregs.gp_sp);
#elif defined(__OpenBSD__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(at->sc_rsp);
#elif defined(__OpenBSD__) && defined(__aarch64__)
    return static_cast<std::uintptr_t>(at->sc_sp);
#elif defined(__NetBSD__)
    return static_cast<std::uintptr_t>(_UC_MACHINE_SP(at));
#elif defined(__linux__) && defined(__x86_64__)
    return static_cast<std::uintptr_t>(std::span(at->uc_mcontext.gregs)[REG_RSP]);
#elif defined(__linux__) && defined(__i386__)
    return static_cast<std::uintptr_t>(std::span(at->uc_mcontext.gregs)[REG_ESP]);
#elif defined(__linux__) && defined(__aarch64__)
    return static_cast<std::uintptr_t>(at->uc_mcontext.sp);
#elif defined(__linux__) && defined(__arm__)
    return static_cast<std::uintptr_t>(at->uc_mcontext.arm_sp);
#elif defined(__linux__) && defined(__riscv)
    return static_cast<std::uintptr_t>(
        std::span(at->uc_mcontext.__gregs)[2]); // x2 is the sp
#else
    return 0;
#endif
}

void say() {
#if defined(__ANDROID__)
    // Nobody reads an app's stderr: its log is logcat.
    __android_log_write(ANDROID_LOG_FATAL, "raylib", NOTICE.data());
#else
    // There is nobody left to tell that the log refused it.
    [[maybe_unused]] const ssize_t written =
        write(STDERR_FILENO, NOTICE.data(), NOTICE.size());
#endif
}

// A signal somebody sent, kill or raise, and not the fault of an instruction, which
// happens again when the handler returns.
bool was_sent(const siginfo_t &info) {
    const int code = info.si_code;
#if defined(SI_LWP)
    if (code == SI_LWP) return true;
#endif
#if defined(__APPLE__) || defined(__OpenBSD__)
    // Its code is a fault's on these. The address is 0, and a fault at 0 that is raised again
    // is the same crash, at the same place.
    if (info.si_addr == nullptr) return true;
#endif
    return code <= 0 || code == SI_USER || code == SI_QUEUE;
}

// Says it, and gives the signal back to whoever had it: the default, a core dump;
// ASan's handler, its report; Android's, the tombstone.
// cppcheck-suppress constParameterCallback ; the signature sigaction() calls
// NOLINTNEXTLINE(custom-rmp-raw-pointer,misc-const-correctness): the signature sigaction() calls
void on_fault(int signal, siginfo_t *info, void *context) {
    const bool sent = info == nullptr || was_sent(*info);
    if (!sent && context != nullptr) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): an address, to compare
        const auto address = reinterpret_cast<std::uintptr_t>(info->si_addr);
        // cppcheck-suppress knownConditionTrueFalse ; it reads for no processor, where the stack pointer is not known
        if (is_overflow(address, stack_pointer_of(context))) say();
    }
    for (std::size_t i = 0; i < FAULTS.size(); ++i) {
        if (FAULTS[i] == signal) sigaction(signal, &watch.previous[i], nullptr);
    }
    watch.set = false; // for whoever lived through it, which a test does
    if (!sent) return;
    // Here and now, and not once this returns: on OpenBSD the program went on.
    sigset_t again{};
    sigemptyset(&again);
    sigaddset(&again, signal);
    sigprocmask(SIG_UNBLOCK, &again, nullptr);
    raise(signal);
}

} // namespace

bool lend_alternate_stack() {
    stack_t current{};
    if (sigaltstack(nullptr, &current) != 0) return false;
    if ((current.ss_flags & SS_DISABLE) == 0) return false;
    stack_t ours{};
#if defined(__FreeBSD__) || defined(__APPLE__) || defined(__NetBSD__) || \
    defined(__OpenBSD__)
    ours.ss_sp = reinterpret_cast<decltype(ours.ss_sp)>(alternate.bytes.data());
#else
    ours.ss_sp = alternate.bytes.data();
#endif
    ours.ss_size = alternate.bytes.size();
    return sigaltstack(&ours, nullptr) == 0;
}

void take_alternate_stack_back() {
    stack_t off{};
    off.ss_flags = SS_DISABLE;
    // macOS reads the size of one that is being taken away.
    off.ss_size = alternate.bytes.size();
    sigaltstack(&off, nullptr);
}

void watch_stack() {
    (void)lend_alternate_stack();
    if (watch.set) return;
    watch.set = true;
    for (std::size_t i = 0; i < FAULTS.size(); ++i) {
        struct sigaction now{};
        if (sigaction(FAULTS.at(i), nullptr, &now) != 0) continue;
        if ((now.sa_flags & SA_SIGINFO) != 0 && now.sa_sigaction == on_fault) continue;
        watch.previous.at(i) = now;
        struct sigaction ours{};
        ours.sa_sigaction = on_fault;
        ours.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&ours.sa_mask);
        sigaction(FAULTS.at(i), &ours, nullptr);
    }
}

#elif defined(RMP_STACK_WATCH_WINDOWS)

namespace {

constexpr unsigned long STACK_OVERFLOW = 0xC00000FDUL;
constexpr unsigned long STANDARD_ERROR = static_cast<unsigned long>(-12);

// EXCEPTION_POINTERS and the head of EXCEPTION_RECORD, as <winnt.h> lays them out.
struct Record {
    unsigned long code;
};
struct Pointers {
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): Win32's own layout
    const Record *record;
};

// Said, and the search goes on: whoever was going to end the program does.
// NOLINTNEXTLINE(custom-rmp-raw-pointer): the signature Windows calls
long __stdcall on_exception(struct _EXCEPTION_POINTERS *what) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,custom-rmp-raw-pointer)
    const auto *pointers = reinterpret_cast<const Pointers *>(what);
    if (pointers->record->code == STACK_OVERFLOW) {
        unsigned long written = 0;
        WriteFile(GetStdHandle(STANDARD_ERROR), NOTICE.data(),
                  static_cast<unsigned long>(NOTICE.size()), &written, nullptr);
        // A game has no console: a debugger, or DebugView, shows this one.
        OutputDebugStringA(NOTICE.data());
    }
    return 0; // EXCEPTION_CONTINUE_SEARCH
}

bool watching = false;

} // namespace

// Windows runs the handler on the same stack, in what it keeps back of it.
void watch_stack() {
    unsigned long kept = 32UL * 1024;
    SetThreadStackGuarantee(&kept);
    if (watching) return;
    watching = AddVectoredExceptionHandler(0, on_exception) != nullptr;
}

bool lend_alternate_stack() { return false; }
void take_alternate_stack_back() {}

#else

void watch_stack() {}
bool lend_alternate_stack() { return false; }
void take_alternate_stack_back() {}

#endif

// --- how much of it a run uses ---------------------------------------------

#if defined(RMP_STACK_WATCH_NONE)

void paint_stack() {}
std::size_t stack_used() { return 0; }
std::size_t stack_size() { return 0; }

#else

// What it reads and writes is the stack below it, which is nobody's: ASan may have
// marked it, and the compiler may not take these into another function's frame.
#if defined(_MSC_VER) && !defined(__clang__)
#define RMP_ON_THE_BARE_STACK __declspec(noinline) __declspec(no_sanitize_address)
#elif defined(__clang__)
#define RMP_ON_THE_BARE_STACK \
    [[gnu::noinline, clang::no_sanitize("address", "undefined")]]
#else
#define RMP_ON_THE_BARE_STACK \
    [[gnu::noinline, gnu::no_sanitize_address, gnu::no_sanitize_undefined]]
#endif

namespace {

constexpr std::uint64_t PAINT = 0xA5C3A5C3A5C3A5C3ULL;
constexpr std::size_t PAGE = 4096;
// Left alone right under whoever paints: the frames of the painting itself.
constexpr std::size_t OWN = std::size_t{ 4 } * 1024;

struct Painted {
    std::uintptr_t top = 0; // where paint_stack()'s caller was
    std::uintptr_t lowest = 0; // the last byte painted; 0 when nothing was
};

Painted painted;

// The stack, grown a page at a time down to `left` pages under the caller: the system
// gives it in order, and a page touched far past the last one is a crash. Each call is
// handed the page above, whole: Clang kept two bytes of a page nobody else saw, the stack
// hardly grew, and Windows ended the run at the painting.
RMP_ON_THE_BARE_STACK int grow(const std::size_t left,
                               const std::span<const volatile unsigned char> above) {
    std::array<volatile unsigned char, PAGE> page;
    page.front() = static_cast<unsigned char>(above.front() + 1);
    page.back() = 1;
    return left == 0 ? page.front() : grow(left - 1, page) + page.back();
}

// The words from `first` to `last`, both addresses of the stack.
RMP_ON_THE_BARE_STACK std::span<volatile std::uint64_t> words(const std::uintptr_t first,
                                                              const std::uintptr_t last) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr,custom-rmp-raw-pointer)
    auto *const at = reinterpret_cast<volatile std::uint64_t *>(first);
    return { at, (last - first) / sizeof(std::uint64_t) };
}

// Where this function's caller is, near enough.
RMP_ON_THE_BARE_STACK std::uintptr_t here() {
    volatile unsigned char mark = 0;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return reinterpret_cast<std::uintptr_t>(&mark) & ~std::uintptr_t{ 15 };
}

// Valgrind's memcheck calls a write under the stack pointer a mistake, and it is one
// anywhere but here. Its own library is in what it preloads.
bool under_valgrind() {
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): what getenv() hands back, read at once
    const char *preloaded = std::getenv("LD_PRELOAD");
    return preloaded != nullptr &&
        std::string_view(preloaded).find("vgpreload") != std::string_view::npos;
}

} // namespace

RMP_ON_THE_BARE_STACK void paint_stack() {
    painted = {};
    if (under_valgrind()) return;
    const std::array<const volatile unsigned char, 1> first{ 0 };
    (void)grow(STACK_PAINTED / PAGE, first);
    painted.top = here();
    painted.lowest = painted.top - STACK_PAINTED;
    for (volatile std::uint64_t &word : words(painted.lowest, painted.top - OWN))
        word = PAINT;
}

RMP_ON_THE_BARE_STACK std::size_t stack_used() {
    if (painted.lowest == 0) return 0;
    std::size_t untouched =
        0; // NOLINT(misc-const-correctness): the loop below counts in it
    for (const volatile std::uint64_t &word : words(painted.lowest, painted.top - OWN)) {
        if (word != PAINT) break;
        untouched += sizeof(word);
    }
    return STACK_PAINTED - untouched;
}

std::size_t stack_size() {
#if defined(RMP_STACK_WATCH_WINDOWS)
    std::uintptr_t low = 0;
    std::uintptr_t high = 0;
    GetCurrentThreadStackLimits(&low, &high);
    return high - low;
#else
    struct rlimit limit{};
    if (getrlimit(RLIMIT_STACK, &limit) != 0 || limit.rlim_cur == RLIM_INFINITY) return 0;
    return static_cast<std::size_t>(limit.rlim_cur);
#endif
}

#endif

} // namespace rmp::app::detail
