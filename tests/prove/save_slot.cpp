// The name of a save, which becomes the name of a file.
#include "prove.h"
#include "rmp/save/save.cpp"

using namespace rmp::save;
using namespace rmp::save::detail;

// PROVES src/rmp/save/save.cpp: valid_slot
// WITH TEXT 8 ITEMS 2 UNWIND 257
// BREAKS src/rmp/save/save.cpp: `slot.front() == '.') return false;` -> `false) return false;`
// BREAKS src/rmp/save/save.cpp: `c == '_' || c == '-' || c == '.';` -> `c == '_' || c == '-' || c == '.' || c == '/';`
void prove_a_save_is_a_file_of_its_folder() {
    char said[6];
    for (char &c : said) c = any<char>();
    const auto size = any_of<std::size_t>(0, 6);
    if (!valid_slot(std::string_view(static_cast<const char *>(said), size))) return;
    RMP_HOLDS(size > 0 && said[0] != '.',
              "a name, and not a hidden one or the folder above");
    for (std::size_t i = 0; i < size; ++i) {
        RMP_HOLDS(said[i] != '/' && said[i] != '\\' && said[i] != ':' && said[i] != '\0',
                  "no way out of the folder");
    }
}
