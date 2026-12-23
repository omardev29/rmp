// The name of the control that has the focus.
#include "prove.h"
#include "rmp/ui/focus.cpp"

using namespace rmp::ui;
using namespace rmp::ui::detail;

// PROVES src/rmp/ui/focus.cpp: copy_name, view
// WITH TEXT 4 ITEMS 2 UNWIND 66
// BREAKS src/rmp/ui/focus.cpp: `s.size() < dst.size() - 1 ? s.size() : dst.size() - 1;` -> `s.size() < dst.size() ? s.size() : dst.size();`
void prove_a_name_is_kept_whole_or_cut() {
    char letters[70];
    Name kept;
    const auto length = any_of<std::size_t>(0, 70);
    copy_name(kept, std::string_view(letters, length));
    RMP_HOLDS(kept[length < kept.size() - 1 ? length : kept.size() - 1] == '\0',
              "it ends where it does");
}
