// The records a frame of the interface hands Clay, whose memory is kept for the next one.
#include "prove.h"
#include "rmp/ui/recycled.h"

// Added, popped and cleared in any order: what add() gives is as new, whatever was in its place
// before; what was added is there as it was left; and there are as many as were added.
// PROVES src/rmp/ui/recycled.h: add, empty, size, last, at, pop, clear, forget
// WITH ITEMS 5 UNWIND 7
// BREAKS src/rmp/ui/recycled.h: `        *_all[_used] = T{};` -> `        ;`
// BREAKS src/rmp/ui/recycled.h: `        if (_used == 0) return;` -> `        ;`
// BREAKS src/rmp/ui/recycled.h: `        if (_used == _all.size()) _all.push_back(std::make_unique<T>());` -> `        if (_used > _all.size()) _all.push_back(std::make_unique<T>());`
void prove_a_record_is_new_and_stays_as_it_was_left() {
    rmp::ui::detail::Recycled<int> records;
    std::size_t many = 0;
    bool first = false; // whether the first one is still the 7 below
    for (int i = 0; i < 5; ++i) {
        switch (any_of(0, 3)) {
            case 0:
            case 1: {
                int &made = records.add();
                RMP_HOLDS(made == 0, "a record is as new");
                made = many == 0 ? 7 : 9;
                if (many == 0) first = true;
                ++many;
                RMP_HOLDS(records.last() == made, "and the last one is it");
                break;
            }
            case 2:
                records.pop();
                if (many > 0) --many;
                break;
            default:
                if (any<bool>()) {
                    records.clear();
                } else {
                    records.forget();
                }
                many = 0;
        }
        if (many == 0) first = false;
        RMP_HOLDS(records.size() == many, "as many as were added");
        RMP_HOLDS(records.empty() == (many == 0), "and none is none");
        if (first) RMP_HOLDS(records.at(0) == 7, "one stays as it was left");
    }
}
