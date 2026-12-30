// What is on the GPU: a texture's handles, copied, moved and thrown away in any order.
#include "prove.h"
#include "raylib_stub.h"
#include "raylib_rules.h"
#include "rmp/assets/resource.cpp"

namespace {

// One thing done with the two handles there are.
void step(rmp::Texture &one, rmp::Texture &two, int which) {
    switch (which) {
        case 0:
            two = one;
            break;
        case 1:
            one = two;
            break;
        case 2:
            two = std::move(one);
            break;
        case 3: {
            rmp::Texture none;
            one = std::move(none);
            break;
        }
        default: {
            const rmp::Texture third(two);
            RMP_HOLDS(third.valid() == two.valid(), "a copy is the same one");
        }
    }
}

// Every step there is, from the place `first` leads to. Two handles are both on the texture, or
// one is, or the other, or none; one step from the start reaches each, so the four proofs below are
// every step from everywhere. One after another: left open all at once, ESBMC does not finish.
void every_step_after(int first) {
    InitWindow(8, 8, "");
    for (int next = 0; next < 5; ++next) {
        const Texture2D loaded = LoadTexture("a");
        RMP_GIVEN(loaded.id != 0); // the loaders give no handle to one that is not there
        {
            rmp::Texture one(
                rmp::detail::adopt(rmp::detail::ResourceKind::TEXTURE, loaded));
            rmp::Texture two;
            if (first >= 0) step(one, two, first);
            step(one, two, next);
            if (one.valid())
                RMP_HOLDS(one.raw().id == loaded.id, "what a handle holds is there");
            if (one.valid() || two.valid()) {
                RMP_HOLDS(rmp_rl_alive(RMP_RL_TEXTURE) == 1, "and still on the GPU");
            }
        }
        const bool all_gone = rmp_rl_alive(RMP_RL_TEXTURE) == 0;
        RMP_HOLDS(all_gone, "nothing is left on it");
        RMP_GIVEN(all_gone); // proved above; what is wrong once is not followed further
    }
}

} // namespace

// The last handle to go is what unloads a texture, and it does it once: nothing is used after it,
// and nothing is left behind. From the start, one handle on it:
// PROVES src/rmp/assets/resource.cpp: adopt_owned, retain, release, payload, find, let_go, unload_payload
// PROVES include/rmp/assets.h: Resource, trade, slot
// WITH TEXT 4 ITEMS 3 UNWIND 10
// BREAKS src/rmp/assets/resource.cpp: `    unload_payload(slot);` -> ``
void prove_a_texture_goes_once_with_its_last_handle() { every_step_after(-1); }

// And with both on it,
// PROVES src/rmp/assets/resource.cpp: adopt_owned, retain, release, payload, find, let_go, unload_payload
// PROVES include/rmp/assets.h: Resource, trade, slot
// WITH TEXT 4 ITEMS 3 UNWIND 10
// BREAKS include/rmp/assets.h: `Resource(const Resource &other) : _slot(other.slot()) { retain(_slot); }` -> `Resource(const Resource &other) : _slot(other.slot()) {}`
// BREAKS src/rmp/assets/resource.cpp: `if (data != nullptr && --data->refs == 0) let_go(key.index);` -> `if (data != nullptr) let_go(key.index);`
void prove_it_goes_once_with_two_handles_on_it() { every_step_after(0); }

// with none,
// PROVES src/rmp/assets/resource.cpp: adopt_owned, retain, release, payload, find, let_go, unload_payload
// PROVES include/rmp/assets.h: Resource, trade, slot
// WITH TEXT 4 ITEMS 3 UNWIND 10
// BREAKS src/rmp/assets/resource.cpp: `    unload_payload(slot);` -> `    unload_payload(slot);\n    unload_payload(slot);`
void prove_nothing_comes_back_once_it_is_gone() { every_step_after(1); }

// and with the one it was moved to.
// PROVES src/rmp/assets/resource.cpp: adopt_owned, retain, release, payload, find, let_go, unload_payload
// PROVES include/rmp/assets.h: Resource, trade, slot
// WITH TEXT 4 ITEMS 3 UNWIND 10
// BREAKS include/rmp/assets.h: `_slot(other.trade({}))` -> `_slot(other.slot())`
void prove_a_moved_handle_lets_go_of_it() { every_step_after(2); }
