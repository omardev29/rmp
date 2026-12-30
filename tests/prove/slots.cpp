// The keys behind an rmp::Handle and an rmp::Texture: what each still finds, whatever is taken,
// dropped and given back, and in what order.
#include "prove.h"
#include "rmp/assets/slots.h"

// Two keys kept from any moment, while places come and go. One finds what was put there for it
// until that is dropped, and from then on nothing: not when its place is empty, not when somebody
// else is in it, and not when the place has been used as often as it can be.
// PROVES src/rmp/assets/slots.h: take, taken, holds, at, drop, give_back, size, set_generation
// WITH ITEMS 4 UNWIND 6
// BREAKS src/rmp/assets/slots.h: `            ++cell.generation;` -> `            ;`
// BREAKS src/rmp/assets/slots.h: `        if (cell.generation == LAST) {` -> `        if (cell.generation == 0) {`
// BREAKS src/rmp/assets/slots.h: `_cells[index].state != State::DROPPED) return;` -> `_cells[index].state == State::SPENT) return;`
// BREAKS src/rmp/assets/slots.h: `return taken(key.index) && _cells[key.index].generation == key.generation;` -> `return taken(key.index);`
// BREAKS src/rmp/assets/slots.h: `return index < _cells.size() && _cells[index].state == State::TAKEN;` -> `return _cells[index].state == State::TAKEN;`
void prove_a_key_finds_its_own_or_nothing() {
    rmp::detail::Slots<int> slots;
    rmp::detail::SlotKey mine = slots.take();
    // A place used any number of times before, its last one included.
    const auto times = any<unsigned>();
    RMP_GIVEN(times != 0);
    mine = slots.set_generation(mine.index, times);
    slots.at(mine.index) = 7;
    bool there = true;
    rmp::detail::SlotKey other;
    bool other_there = false;
    for (int i = 0; i < 3; ++i) {
        switch (any_of(0, 2)) {
            case 0: {
                const rmp::detail::SlotKey made = slots.take();
                RMP_HOLDS(slots.holds(made), "what was just put there is there");
                RMP_HOLDS(!(made == mine), "nobody is given a key that was given");
                RMP_HOLDS(!there || made.index != mine.index, "nor a place in use");
                slots.at(made.index) = 9;
                other = made;
                other_there = true;
                break;
            }
            case 1: {
                const auto index = any_of<unsigned>(0, 4);
                const bool was = slots.taken(index);
                const int had = slots.drop(index);
                RMP_HOLDS(was || had == 0, "nothing comes out of an empty place");
                RMP_HOLDS(!slots.taken(index), "and it is empty after");
                if (index == mine.index) {
                    RMP_HOLDS(!there || had == 7, "what was there is handed back");
                    there = false;
                }
                if (index == other.index) other_there = false;
                break;
            }
            default:
                slots.give_back(any_of<unsigned>(0, 4));
        }
        RMP_HOLDS(slots.holds(mine) == there, "a key finds its own, or nothing");
        RMP_HOLDS(slots.holds(other) == other_there, "and so does the last one made");
        if (there) RMP_HOLDS(slots.at(mine.index) == 7, "as it was left");
        RMP_HOLDS(!slots.holds({}), "and the key of nothing finds nothing");
    }
}
