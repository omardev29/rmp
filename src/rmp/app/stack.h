// ---------------------------------------------------------------------------
// stack.h -- the stack: its end, said when a game gets there, and how much of it a run
// used. stack.cpp has the how.
//
// Apart from internal.h, and with no raylib in it: tests/stack_canary.cpp is this
// and its .cpp alone, so that every platform can build it in a second and see the
// notice come out.
// ---------------------------------------------------------------------------

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace rmp::app::detail {

// From here on, a stack overflow of the calling thread is said before the system ends
// the program. begin_run() calls it on the game's thread, before anything else can
// recurse; called again, it does nothing but give a new thread its alternate stack.
void watch_stack();

// The line that says it, its end of line included.
std::string_view overflow_notice();

// Whether a fault at `address` is the stack having run out, with the stack pointer at
// `stack_pointer`. Near a stack pointer there is always stack, mapped and writable:
// what faults there is past its end. A frame touches the page past the end a little under
// the stack pointer -- a call, a push, the red zone, a probe -- or, when it took room for
// its locals in one step, anywhere up to that room above it.
inline constexpr std::uintptr_t FAULT_BELOW = std::uintptr_t{ 64 } * 1024;
inline constexpr std::uintptr_t FAULT_ABOVE = std::uintptr_t{ 1024 } * 1024;

[[nodiscard]] constexpr bool is_overflow(const std::uintptr_t address,
                                         const std::uintptr_t stack_pointer) {
    if (stack_pointer == 0) return false; // not known here
    return address < stack_pointer ? stack_pointer - address <= FAULT_BELOW
                                   : address - stack_pointer <= FAULT_ABOVE;
}

// An alternate stack for the calling thread's signal handlers: a handler with no stack
// left cannot run. True when this gave it one, and false when the thread had one
// already -- ASan's, Android's -- or the system has no such thing. Given to one thread,
// the game's.
bool lend_alternate_stack();
void take_alternate_stack_back();

// --- how much of it a run uses ---------------------------------------------
// A smoke run (RAY_TEST_MAX_FRAMES) measures its own, on every platform, and one over
// STACK_LIMIT is a run that failed: the smallest stack a player's system gives the game
// is 1 MB -- Windows, iOS, Android -- and the game's own code has to fit there too.
// On the web it is the browser's test that measures (cmake/web/rmp_web.js).
inline constexpr std::size_t STACK_LIMIT = std::size_t{ 256 } * 1024;

// Writes a pattern over the stack under the caller, as far as STACK_PAINTED.
inline constexpr std::size_t STACK_PAINTED = 2 * STACK_LIMIT;
void paint_stack();

// The deepest the stack went under paint_stack()'s caller since then, in bytes: where the
// pattern is no longer there. STACK_PAINTED means that or more, and 0 that nothing was
// painted -- the web, or under valgrind, which takes the painting for a mistake.
[[nodiscard]] std::size_t stack_used();

// How much stack the system gives the calling thread, the game's; 0 when it does not say.
[[nodiscard]] std::size_t stack_size();

} // namespace rmp::app::detail
