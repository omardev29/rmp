// The pack a release reads its resources from: a file beside the game, which anybody can edit.
#include "prove.h"
#include "rmp/assets/pack.cpp"

namespace rres = rmp::assets::detail::rres;

namespace {
template <std::size_t N> void fill(std::uint8_t (&bytes)[N]) {
    for (std::uint8_t &b : bytes) b = any<std::uint8_t>();
}
} // namespace

// A chunk's info is asked for at any place there is, and is one whose bytes are in the pack, or none.
// PROVES src/rmp/assets/pack.cpp: read_info, u32_at, MemorySource
// WITH UNWIND 42
// BREAKS src/rmp/assets/pack.cpp: `if (offset > _bytes.size() || _bytes.size() - offset < out.size()) return false;` -> `if (offset + out.size() > _bytes.size()) return false;`
// BREAKS src/rmp/assets/pack.cpp: `if (pack.size() - at - INFO_SIZE < info.packed_size) return std::nullopt;` -> ``
void prove_a_chunks_bytes_are_in_the_pack() {
    std::uint8_t file[40];
    fill(file);
    const auto size = any_of<std::size_t>(0, 40);
    rres::MemorySource pack(
        std::span<const std::uint8_t>(static_cast<const std::uint8_t *>(file), size));
    const auto at = any<std::uint64_t>();
    if (const auto info = rres::read_info(pack, at)) {
        RMP_HOLDS(at <= size && info->packed_size <= size - at,
                  "where its bytes are is in the pack");
    }
}

// The directory says how many names it has and how long each one is, and is believed in neither.
// PROVES src/rmp/assets/pack.cpp: entries_of
// WITH TEXT 8 ITEMS 22 UNWIND 24
// BREAKS src/rmp/assets/pack.cpp: `if (data.size() - at < name_size) return std::nullopt;` -> ``
// BREAKS src/rmp/assets/pack.cpp: `if (data.size() - at < 16) return std::nullopt;` -> ``
void prove_a_directory_is_read_inside_itself() {
    rres::Contents directory;
    const int size = any_of(0, 20);
    for (int i = 0; i < size; ++i) directory.data.push_back(any<std::uint8_t>());
    if (any<bool>()) directory.props.push_back(any<std::uint32_t>());
    if (const auto entries = rres::entries_of(directory)) {
        for (const auto &e : *entries) RMP_HOLDS(!e.name.empty(), "a name");
    }
}

// Whatever path a game asks for, the name looked up in the pack leads nowhere above it.
// PROVES src/rmp/assets/pack.cpp: packed_name, segments
// WITH TEXT 8 ITEMS 6 UNWIND 8
// BREAKS src/rmp/assets/pack.cpp: `if (file[i].empty() || file[i] == "..") return std::nullopt;` -> `if (file[i].empty()) return std::nullopt;`
void prove_a_name_in_the_pack_leads_nowhere_above_it() {
    char path[5];
    for (char &c : path) c = any<char>();
    const auto name = rres::packed_name(
        "", std::string_view(static_cast<const char *>(path), any_of<std::size_t>(0, 5)));
    if (!name) return;
    RMP_HOLDS(!name->empty() && name->front() != '/' && name->back() != '/',
              "a file's name");
    for (std::size_t i = 0; i + 1 < name->size(); ++i) {
        const bool begins = i == 0 || (*name)[i - 1] == '/';
        const bool ends = i + 2 == name->size() || (*name)[i + 2] == '/';
        RMP_HOLDS(!(begins && ends && (*name)[i] == '.' && (*name)[i + 1] == '.'),
                  "no way up in it");
    }
}
