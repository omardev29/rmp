// What is on the GPU: a texture's handles, copied, moved and thrown away in any order.
#include "prove.h"
#include "raylib_stub.h"
#include "raylib_rules.h"
#include "rmp/assets/resource.cpp"

// The last handle to go is what unloads a texture, and it does it once: nothing is used after it,
// and nothing is left behind.
// PROVES src/rmp/assets/resource.cpp: adopt_owned, retain, release, payload, free_slot, empty, unload_payload
// PROVES include/rmp/assets.h: Resource, trade, slot
// WITH TEXT 4 ITEMS 3 UNWIND 10
// BREAKS include/rmp/assets.h: `Resource(const Resource &other) : _slot(other.slot()) { retain(_slot); }` -> `Resource(const Resource &other) : _slot(other.slot()) {}`
// BREAKS src/rmp/assets/resource.cpp: `if (--data.refs == 0) empty(data);` -> `--data.refs;`
void prove_a_texture_goes_once_with_its_last_handle() {
    InitWindow(8, 8, "");
    const Texture2D loaded = LoadTexture("a");
    RMP_GIVEN(loaded.id != 0); // the loaders give no handle to one that is not there
    {
        rmp::Texture one(rmp::detail::adopt(rmp::detail::ResourceKind::TEXTURE, loaded));
        rmp::Texture two;
        for (int i = 0; i < 3; ++i) {
            switch (any_of(0, 4)) {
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
        if (one.valid())
            RMP_HOLDS(one.raw().id == loaded.id, "what a handle holds is there");
        if (one.valid() || two.valid()) {
            RMP_HOLDS(rmp_rl_alive(RMP_RL_TEXTURE) == 1, "and still on the GPU");
        }
    }
    RMP_HOLDS(rmp_rl_alive(RMP_RL_TEXTURE) == 0, "nothing is left on it");
}
