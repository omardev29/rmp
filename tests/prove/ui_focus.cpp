// The name of the control that has the focus.
#include "prove.h"
#include "rmp/container/container.cpp"
#include "rmp/ui/focus.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/focus.cpp: focus_entry, drop_focus
// WITH TEXT 4 ITEMS 2 UNWIND 66
// BREAKS src/rmp/ui/focus.cpp: `    target.name = entry.name;` -> ``
// BREAKS src/rmp/ui/focus.cpp: `    target.name.clear();` -> ``
// IKOS polyhedra
void prove_a_name_is_kept_whole_or_cut() {
    char letters[70];
    any_bytes(letters);
    const auto length = any_of<std::size_t>(0, 70);
    const Entry entry{ .id = 7, .name = Name::cut(std::string_view(letters, length)) };
    focus_entry(entry);
    RMP_HOLDS(target.name.size() <= length && target.name.size() <= 47,
              "what fits of it");
    RMP_HOLDS(target.name.size() == entry.name.size(), "and all of that");
    if (length <= 47) RMP_HOLDS(target.name.size() == length, "whole, when it is short");
    drop_focus();
    RMP_HOLDS(target.id == 0 && target.name.empty(), "and nothing when nobody has it");
}
