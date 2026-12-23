// What is held down, for any binding a game makes and any thing a device says.
#include "prove.h"
#include "rmp/input/input.cpp"

using namespace rmp::input;
using namespace rmp::input::detail;

// PROVES src/rmp/input/input.cpp: in_range, binding_down, binding_amount, set_deadzone
// WITH TEXT 4 ITEMS 2 UNWIND 6
// BREAKS src/rmp/input/input.cpp: `bool in_range(int value, int limit) { return value >= 0 && value < limit; }` -> `bool in_range(int value, int limit) { return value < limit; }`
// BREAKS src/rmp/input/input.cpp: `reading.deadzone = value < 0.0f ? 0.0f : (value > 0.95f ? 0.95f : value);` -> `reading.deadzone = value;`
void prove_an_amount_is_between_none_and_whole() {
    set_deadzone(any<float>());
    DeviceState now;
    const int axis = any_of(0, DeviceState::AXES - 1);
    const float pushed = any<float>();
    RMP_GIVEN(pushed >= -1 && pushed <= 1);
    now.axes[static_cast<std::size_t>(axis)] = pushed;
    Binding any_binding{};
    any_binding.device = static_cast<Device>(any_of(0, 3));
    any_binding.code = any<std::int16_t>();
    any_binding.sign = any<std::int8_t>();
    const float amount = binding_amount(any_binding, now);
    RMP_HOLDS(amount >= 0 && amount <= 1, "an amount");
    binding_down(any_binding, now);
}
