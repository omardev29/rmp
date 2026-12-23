// The behaviors an object has, taken out of the list they are walked in once the walk is over.
#include "prove.h"
#include "rmp/behavior/behavior.cpp"

using namespace rmp;

namespace {
void moves(void *, Object &, float) {}
void shows(void *, Object &) {}
void meets(void *, Object &, Object &) {}
} // namespace

// Which of the three are dead is gone through one case after another, and not left to the solver: where
// each of the others ends up is then a place it knows.
// PROVES src/rmp/behavior/behavior.cpp: compact, rehook, hooks_of
// WITH TEXT 4 ITEMS 3 UNWIND 9
// BREAKS src/rmp/behavior/behavior.cpp: `owner.dirty = false;\n    rehook(owner);` -> `owner.dirty = false;`
// BREAKS src/rmp/behavior/behavior.cpp: `(ops.draw != nullptr ? HOOK_DRAW : 0U) |` -> ``
void prove_an_object_is_walked_for_the_hooks_it_has() {
    detail::BehaviorOps ops[3];
    unsigned has[3] = {};
    for (int i = 0; i < 3; ++i) {
        if (any<bool>()) ops[i].update = moves;
        if (any<bool>()) ops[i].late_update = moves;
        if (any<bool>()) ops[i].draw = shows;
        if (any<bool>()) ops[i].collision = meets;
        has[i] = (ops[i].update != nullptr ? 1U : 0U) |
            (ops[i].late_update != nullptr ? 2U : 0U) |
            (ops[i].draw != nullptr ? 4U : 0U) | (ops[i].collision != nullptr ? 8U : 0U);
    }
    for (int dead = 0; dead < 8; ++dead) {
        Owner owner;
        unsigned wanted = 0;
        std::size_t alive = 0;
        for (int i = 0; i < 3; ++i) {
            const bool gone = ((dead >> i) & 1) != 0;
            owner.list.push_back(Attached{ i + 1, nullptr, &ops[i], gone, false });
            if (gone) continue;
            ++alive;
            wanted |= has[i];
        }
        owner.hooks = any<unsigned>();
        compact(owner);
        RMP_HOLDS(owner.list.size() == alive, "the dead ones are out");
        int last = 0;
        for (const Attached &a : owner.list) {
            RMP_HOLDS(!a.dead && a.type > last, "and the others are in their order");
            last = a.type;
        }
        RMP_HOLDS(owner.hooks == wanted && !owner.dirty,
                  "each hook that one of them has, and no other");
    }
}
