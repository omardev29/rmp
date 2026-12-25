// The reader of an Aseprite file, for IKOS alone (tools/prove_ikos.py): a file of any size there is
// room for, read in any order for as long as anybody likes. ESBMC proves the same of twelve bytes and
// five reads, and its numbers bit by bit (tests/prove/aseprite.cpp).
#include "prove.h"
#include "rmp/assets/aseprite.cpp"

namespace {

// A file with anything in it, and as long as anything there can be room for.
struct File {
    std::size_t size = any<std::size_t>();
    unsigned char *bytes = nullptr;
    File() {
        RMP_GIVEN(size <= static_cast<std::size_t>(PTRDIFF_MAX));
        bytes = new unsigned char[size];
        any_bytes(bytes, size);
    }
    std::span<const unsigned char> all() const {
        return std::span<const unsigned char>(static_cast<const unsigned char *>(bytes),
                                              size);
    }
};

} // namespace

// Whatever is asked of it, in whatever order and however often, a cursor reads nothing outside of
// its bytes. This is what every chunk of a file somebody downloaded goes through.
// PROVES src/rmp/assets/aseprite.cpp: Cursor, le16, le32, u8, u16, u32, s16, s32, skip, string, text, rest, at, ok, whole, take
// PROVES src/rmp/internal.h: chars_of
// IKOS polyhedra
// IKOS BREAKS src/rmp/assets/aseprite.cpp: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || count > _bytes.size()) {`
// IKOS BREAKS src/rmp/assets/aseprite.cpp: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || count > _bytes.size() - _at + 1) {`
// IKOS BREAKS src/rmp/assets/aseprite.cpp: `return take(2) ? le16(_bytes, _at - 2) : 0U;` -> `return take(1) ? le16(_bytes, _at - 1) : 0U;`
// IKOS BREAKS src/rmp/assets/aseprite.cpp: `return take(4) ? le32(_bytes, _at - 4) : 0U;` -> `return take(4) ? le32(_bytes, _at) : 0U;`
// IKOS BREAKS src/rmp/assets/aseprite.cpp: `        if (!take(length)) return {};` -> `        take(length);`
// IKOS BREAKS src/rmp/assets/aseprite.cpp: `        _at = _bytes.size();\n        return left;` -> `        _at = _bytes.size() + 1;\n        return left;`
void prove_any_reads_of_any_file() {
    const File file;
    rmp::animation::detail::Cursor c(file.all());
    while (any<bool>()) {
        switch (any_of(0, 9)) {
            case 0:
                c.u8();
                break;
            case 1:
                c.u16();
                break;
            case 2:
                c.u32();
                break;
            case 3:
                c.s16();
                break;
            case 4:
                c.s32();
                break;
            case 5:
                c.skip(any<std::size_t>());
                break;
            case 6:
                c.string();
                break;
            case 7:
                RMP_HOLDS(c.text().size() <= file.size, "a text of the file");
                break;
            case 8:
                RMP_HOLDS(c.rest().size() <= file.size, "what is left of it");
                break;
            default:
                c.whole();
                break;
        }
        RMP_HOLDS(c.at() <= file.size, "it stands inside the file");
        c.ok();
    }
}
