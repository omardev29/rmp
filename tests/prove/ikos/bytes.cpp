// The reader every file of a game goes through -- a sheet, a dialogue, the resource pack -- for IKOS
// alone (tools/prove_ikos.py): a file of any size there is room for, read in any order for as long as
// anybody likes. ESBMC proves the same of twelve bytes and four reads, and its numbers bit by bit
// (tests/prove/bytes.cpp).
#include "prove.h"
#include "rmp/bytes.h"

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

// Whatever is asked of it, in whatever order and however often, a reader reads nothing outside of
// its bytes. This is what every file somebody downloaded goes through.
// PROVES src/rmp/bytes.h: ByteReader, two, u8, u16, u32, s16, s32, f32, skip, block, text, rest, count, refuse, at, ok, whole, take
// PROVES src/rmp/internal.h: chars_of
// IKOS polyhedra
// IKOS BREAKS src/rmp/bytes.h: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || count > _bytes.size()) {`
// IKOS BREAKS src/rmp/bytes.h: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || count > _bytes.size() - _at + 1) {`
// IKOS BREAKS src/rmp/bytes.h: `return take(2) ? two(_at - 2) : 0U;` -> `return take(1) ? two(_at - 1) : 0U;`
// IKOS BREAKS src/rmp/bytes.h: `return take(4) ? two(_at - 4) |` -> `return take(4) ? two(_at) |`
// IKOS BREAKS src/rmp/bytes.h: `        if (!take(count)) return {};` -> `        take(count);`
// IKOS BREAKS src/rmp/bytes.h: `        _at = _bytes.size();\n        return left;` -> `        _at = _bytes.size() + 1;\n        return left;`
void prove_any_reads_of_any_file() {
    const File file;
    rmp::detail::ByteReader in(file.all());
    while (any<bool>()) {
        switch (any_of(0, 11)) {
            case 0:
                in.u8();
                break;
            case 1:
                in.u16();
                break;
            case 2:
                in.u32();
                break;
            case 3:
                in.s16();
                break;
            case 4:
                in.s32();
                break;
            case 5:
                in.skip(any<std::size_t>());
                break;
            case 6:
                in.f32();
                break;
            case 7:
                RMP_HOLDS(in.text(any<std::size_t>()).size() <= file.size,
                          "a text of the file");
                break;
            case 8:
                RMP_HOLDS(in.rest().size() <= file.size, "what is left of it");
                break;
            case 9:
                in.count(any_of<std::size_t>(1, 64));
                break;
            case 10:
                in.refuse();
                break;
            default:
                in.whole();
                break;
        }
        RMP_HOLDS(in.at() <= file.size, "it stands inside the file");
        in.ok();
    }
}
