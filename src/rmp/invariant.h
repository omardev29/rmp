#pragma once
// ---------------------------------------------------------------------------
// What the framework promises itself. Private to src/rmp/.
//
//     RMP_INVARIANT(walking >= 0, "a walk that ends is one that began");
//
// Each is something that holds whatever the GAME does, so one that does not is a
// bug of the framework: a Debug build names the line and stops there, where the
// state is still to be seen, and not ten frames later where it hurts. A mistake
// of the game's is never one (RMP_REPORT_ONCE), nor is a file, a device or a
// disk that is not as it should be: those are answered, and the game goes on.
//
// The condition changes nothing, for a release has none of it: it is compiled,
// so it cannot rot, and no code is made of it. In Debug it costs what it
// says, so what is asked for every object is one comparison, and a walk over all
// of them is asked once a pass.
//
// Every test, property, fuzz target, example played and frame of a Debug game
// asks them all, which is the point: nobody has to think of the case. A build
// that measures the TESTS (coverage, mutation) has them off, RMP_INVARIANTS=0: what
// an assertion catches there is not what a test did.
//
// And where ESBMC proves a piece of src/rmp (tools/prove.py), each one it reaches is
// proved with it: not that it held in a run, but that it does in every one.
// ---------------------------------------------------------------------------

// NOLINTBEGIN(cppcoreguidelines-macro-usage): the preprocessor asks it, below
#if !defined(RMP_INVARIANTS)
#if defined(NDEBUG) || (defined(RMP_PRODUCTION_BUILD) && RMP_PRODUCTION_BUILD)
#define RMP_INVARIANTS 0
#else
#define RMP_INVARIANTS 1
#endif
#endif
// NOLINTEND(cppcoreguidelines-macro-usage)

namespace rmp::detail {

// Says which promise was broken, and where, and ends the program: abort(), so a
// debugger and a core dump have the moment. Unless a test swapped that.
// An analyzer is told that nothing comes after it, as in every run but a test's: or it
// follows a program in which the promise is broken, and finds what would come of that.
// NOLINTNEXTLINE(custom-rmp-raw-pointer): __FILE__ and a literal
void invariant_failed(const char *file, int line, const char *promise)
#if defined(__has_attribute)
#if __has_attribute(analyzer_noreturn)
    __attribute__((analyzer_noreturn))
#endif
#endif
    ;

// What it ends with, for the tests: given back, to be put back.
using InvariantHandler = void (*)();
InvariantHandler set_invariant_handler(InvariantHandler handler);

} // namespace rmp::detail

// A macro for __FILE__ and __LINE__, and for the condition not to be asked in a
// release: there it is the operand of a sizeof, read by the compiler and by nobody
// else, so a variable only an invariant reads is used in both.
#if defined(RMP_PROVED_BY_ESBMC)
// The prover's own, known by its name.
extern "C" void __ESBMC_assert(bool, const char *);
#define RMP_INVARIANT(condition, promise) \
    __ESBMC_assert(static_cast<bool>(condition), promise)
#elif defined(__cppcheck__)
// Said the way cppcheck follows: past a promise, it holds.
#define RMP_INVARIANT(condition, promise) \
    do {                                  \
        if (!(condition)) std::abort();   \
    } while (false)
#elif RMP_INVARIANTS
#define RMP_INVARIANT(condition, promise) \
    ((condition) ? static_cast<void>(0)   \
                 : ::rmp::detail::invariant_failed(__FILE__, __LINE__, promise))
#else
// RMP_COVERAGE_OFF(no code is made of it, so nothing runs: a tool counts it all the same)
#define RMP_INVARIANT(condition, promise) static_cast<void>(sizeof((condition) ? 1 : 0))
// RMP_COVERAGE_ON
#endif
