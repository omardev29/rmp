// The stack running out, told from every other crash by where the fault was.
#include "prove.h"
#include "rmp/app/stack.h"

using rmp::app::detail::FAULT_ABOVE;
using rmp::app::detail::FAULT_BELOW;
using rmp::app::detail::is_overflow;

// Whatever address a crash was at, and wherever the stack was: it is called an overflow when
// it is beside the stack pointer, and never when it is not -- a null pointer, a freed block, a
// stack pointer nobody knows.
// PROVES src/rmp/app/stack.h: is_overflow
// BREAKS src/rmp/app/stack.h: `if (stack_pointer == 0) return false; // not known here` -> ``
// BREAKS src/rmp/app/stack.h: `return address < stack_pointer ? stack_pointer` -> `return address > stack_pointer ? stack_pointer`
// BREAKS src/rmp/app/stack.h: `address - stack_pointer <= FAULT_ABOVE` -> `address - stack_pointer >= FAULT_ABOVE`
void prove_only_a_fault_beside_the_stack_pointer_is_an_overflow() {
    const auto address = any<std::uintptr_t>();
    const auto stack = any<std::uintptr_t>();
    const bool said = is_overflow(address, stack);
    if (stack == 0) {
        RMP_HOLDS(!said, "a stack pointer nobody knows says nothing");
        return;
    }
    const std::uintptr_t apart = address < stack ? stack - address : address - stack;
    if (apart <= FAULT_BELOW) RMP_HOLDS(said, "a page past the end is one");
    if (apart > FAULT_ABOVE) RMP_HOLDS(!said, "far from the stack is another crash");
    if (address < 4096 && stack > FAULT_BELOW + 4096)
        RMP_HOLDS(!said, "a null pointer is another crash");
}
