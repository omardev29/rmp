// The reader every file of a game goes through -- a sheet, a dialogue, the resource pack -- over
// bytes that say anything.
#include "prove.h"
#include "rmp/bytes.h"

// Whatever is asked of it and in whatever order, it reads nothing outside of its bytes, never goes
// back, and never says there are more things ahead than there is room for.
// PROVES src/rmp/bytes.h: ByteReader, two, u8, u16, u32, s16, s32, f32, skip, block, text, rest, count, refuse, at, ok, whole, take
// WITH UNWIND 14
// BREAKS src/rmp/bytes.h: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || _at + count > _bytes.size()) {` ON 32
// BREAKS src/rmp/bytes.h: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || count > _bytes.size()) {`
// BREAKS src/rmp/bytes.h: `if (!_ok || many > (_bytes.size() - _at) / smallest) {` -> `if (!_ok || static_cast<std::size_t>(many) * smallest > _bytes.size() - _at) {` ON 32
// BREAKS src/rmp/bytes.h: `if (!_ok || many > (_bytes.size() - _at) / smallest) {` -> `if (!_ok || many > _bytes.size() - _at) {`
void prove_a_reader_stays_in_its_bytes() {
    unsigned char file[12];
    for (unsigned char &b : file) b = any<unsigned char>();
    const auto size = any_of<std::size_t>(0, 12);
    rmp::detail::ByteReader in(
        std::span<const unsigned char>(static_cast<const unsigned char *>(file), size));
    for (int reads = 0; reads < 4; ++reads) {
        const std::size_t before = in.at();
        const bool well = in.ok();
        switch (any_of(0, 9)) {
            case 0:
                RMP_HOLDS(in.u8() <= 0xFF, "a byte");
                break;
            case 1:
                RMP_HOLDS(in.u16() <= 0xFFFF, "two");
                break;
            case 2: {
                const int s = in.s16();
                RMP_HOLDS(s >= -32768 && s <= 32767, "two, with a sign");
                break;
            }
            case 3:
                in.s32();
                break;
            case 4:
                in.f32();
                break;
            case 5:
                in.skip(any<std::size_t>());
                break;
            case 6: {
                const auto asked = any<std::size_t>();
                const std::size_t got = in.text(asked).size();
                RMP_HOLDS(got == (in.ok() ? asked : 0), "all of what was asked, or none");
                break;
            }
            case 7: {
                const auto smallest = any_of<std::size_t>(1, 40);
                const std::size_t many = in.count(smallest);
                RMP_HOLDS(many <= (size - in.at()) / smallest,
                          "as many as the bytes ahead have room for");
                break;
            }
            case 8:
                in.refuse();
                RMP_HOLDS(!in.ok(), "refused is refused");
                break;
            default:
                RMP_HOLDS(in.rest().size() == size - before, "what is left, all of it");
        }
        RMP_HOLDS(in.at() <= size && in.at() >= before,
                  "inside the bytes, and never back");
        RMP_HOLDS(well || !in.ok(), "and what failed stays failed");
        if (in.whole()) RMP_HOLDS(in.at() == size, "whole is all of it");
    }
}
