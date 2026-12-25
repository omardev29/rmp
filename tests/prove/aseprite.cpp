// An Aseprite file, which is whatever somebody downloaded: every chunk's reader over bytes that say
// anything.
#include "prove.h"
#include "rmp/assets/aseprite.cpp"

namespace {

template <std::size_t N> struct Bytes {
    unsigned char b[N];
    std::size_t size;
    Bytes() : size(any_of<std::size_t>(0, N)) {
        for (unsigned char &x : b) x = any<unsigned char>();
    }
    std::span<const unsigned char> all() const {
        return std::span<const unsigned char>(static_cast<const unsigned char *>(b),
                                              size);
    }
};

} // namespace

// Whatever is asked of it and in whatever order, a cursor reads nothing outside of its bytes.
// PROVES src/rmp/assets/aseprite.cpp: Cursor, le16, le32, u8, u16, s16, s32, skip, text, rest, whole
// WITH UNWIND 14
// BREAKS src/rmp/assets/aseprite.cpp: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || _at + count > _bytes.size()) {` ON 32
// BREAKS src/rmp/assets/aseprite.cpp: `if (!_ok || count > _bytes.size() - _at) {` -> `if (!_ok || count > _bytes.size()) {`
void prove_a_cursor_stays_in_its_bytes() {
    const Bytes<12> file;
    rmp::animation::detail::Cursor c(file.all());
    for (int reads = 0; reads < 5; ++reads) {
        const std::size_t before = c.at();
        switch (any_of(0, 6)) {
            case 0:
                RMP_HOLDS(c.u8() <= 0xFF, "a byte");
                break;
            case 1:
                RMP_HOLDS(c.u16() <= 0xFFFF, "two");
                break;
            case 2: {
                const int s = c.s16();
                RMP_HOLDS(s >= -32768 && s <= 32767, "two, with a sign");
                break;
            }
            case 3:
                c.s32();
                break;
            case 4:
                c.skip(any<std::size_t>());
                break;
            case 5:
                RMP_HOLDS(c.text().size() <= file.size, "a text of the file");
                break;
            default:
                RMP_HOLDS(c.rest().size() <= file.size, "what is left");
                break;
        }
        RMP_HOLDS(c.at() <= file.size && c.at() >= before,
                  "inside the file, and never back");
        if (c.whole()) RMP_HOLDS(c.at() == file.size, "whole is all of it");
    }
}

// Bits are read a few at a time, across the bytes, and never past the end of the stream.
// PROVES src/rmp/assets/aseprite.cpp: Bits, peek, take, read
// WITH UNWIND 9
// BREAKS src/rmp/assets/aseprite.cpp: `for (std::uint64_t k = 0; k < 4 && byte + k < _bytes.size(); ++k) {` -> `for (std::uint64_t k = 0; k < 4 && byte + k <= _bytes.size(); ++k) {`
void prove_bits_are_the_streams() {
    const Bytes<8> stream;
    rmp::animation::detail::Bits bits(stream.all(),
                                      any_of<std::uint64_t>(0, stream.size * 8));
    for (int reads = 0; reads < 3; ++reads) {
        const int count = any_of(0, 16);
        std::uint32_t out = 0;
        bits.read(count, out);
        RMP_HOLDS(out < (std::uint32_t{ 1 } << count),
                  "no more bits than were asked for");
    }
}

// A table of codes of any lengths, right or wrong, gives a symbol it was made with or none.
// PROVES src/rmp/assets/aseprite.cpp: build, decode, reverse16
// WITH UNWIND 17
// BREAKS src/rmp/assets/aseprite.cpp: `if (lo == 0) return -1;` -> ``
void prove_a_code_is_a_symbol_of_the_table_or_none() {
    std::array<std::uint8_t, 3> lengths{};
    for (std::uint8_t &length : lengths) length = any_of<std::uint8_t>(0, 15);
    rmp::animation::detail::Table table;
    rmp::animation::detail::build(table, lengths);
    const Bytes<4> stream;
    rmp::animation::detail::Bits bits(stream.all(), stream.size * 8);
    const int symbol = rmp::animation::detail::decode(bits, table);
    RMP_HOLDS(symbol >= -1 && symbol < 3, "a symbol there is");
    if (symbol >= 0)
        RMP_HOLDS(lengths[static_cast<std::size_t>(symbol)] > 0, "and that has a code");
}

// Every size a file can say it has: sixteen bits of frames, of width and of height.
// PROVES src/rmp/assets/aseprite.cpp: bytes_of
// WITH UNWIND 4
// BREAKS src/rmp/assets/aseprite.cpp: `const std::int64_t picture = std::int64_t{ width } * height * 4;` -> `const std::int64_t picture = width * height * 4;`
// IKOS intervals
void prove_a_sheet_of_any_size_costs_something() {
    const std::int64_t bytes = rmp::animation::detail::bytes_of(
        any_of(1, 65535), any_of(1, 65535), any_of(1, 65535));
    RMP_HOLDS(bytes > 0, "and never less than nothing, however big");
}
