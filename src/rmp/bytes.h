#pragma once
// ===========================================================================
// Private to src/rmp/. The one reader of bytes that come out of a file.
//
// An Aseprite sheet, a compiled dialogue and the resource pack are files
// somebody may have cut short, edited or written to break the game, and every
// number in them may say anything. Whatever reads one reads it through here:
// a read that does not fit fails, and so does every read after it, each
// answering 0 or nothing, so the caller asks ok() once, at the end. Little
// endian, as all three are.
//
// CRITICAL: IKOS proves this class for bytes of any size and any number of
// reads, and it has to stay proved: `rmp test ikos bytes` after any change
// here. Each `count <= size - at` is asked before the read it is for, with <
// and never with == or !=, which tell IKOS nothing of which side it is on.
// src/rmp/CLAUDE.md, "What IKOS proves".
// ===========================================================================

// PROVED BY IKOS, in the framework's tests/prove/ikos.txt: ByteReader::ByteReader, ByteReader::at,
//     ByteReader::block, ByteReader::count, ByteReader::f32, ByteReader::ok, ByteReader::refuse,
//     ByteReader::rest, ByteReader::s16, ByteReader::s32, ByteReader::skip, ByteReader::take,
//     ByteReader::text, ByteReader::two, ByteReader::u16, ByteReader::u32, ByteReader::u8,
//     ByteReader::whole

#include "internal.h" // chars_of

#include <rmp/config.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace rmp::detail {

class ByteReader {
public:
    explicit ByteReader(std::span<const unsigned char> bytes RMP_LIFETIMEBOUND_VIEW)
        : _bytes(bytes) {}

    unsigned u8() { return take(1) ? _bytes[_at - 1] : 0U; }
    unsigned u16() { return take(2) ? two(_at - 2) : 0U; }
    std::uint32_t u32() { return take(4) ? two(_at - 4) | (two(_at - 2) << 16) : 0U; }
    int s16() {
        const unsigned value = u16();
        return value < 0x8000U ? static_cast<int>(value)
                               : static_cast<int>(value) - 0x10000;
    }
    std::int32_t s32() {
        const std::uint32_t value = u32();
        return value < 0x80000000U
            ? static_cast<std::int32_t>(value)
            : static_cast<std::int32_t>(std::int64_t{ value } - 0x100000000LL);
    }
    float f32() {
        const std::uint32_t bits = u32();
        float value = 0;
        std::memcpy(&value, &bits, sizeof value);
        return value;
    }

    void skip(std::size_t count) { take(count); }
    // The next `count` bytes, or none when there are fewer.
    std::span<const unsigned char> block(std::size_t count) {
        if (!take(count)) return {};
        return _bytes.subspan(_at - count, count);
    }
    std::string_view text(std::size_t count) { return chars_of(block(count)); }
    // What is left, taken whole.
    std::span<const unsigned char> rest() {
        const std::span<const unsigned char> left = _bytes.subspan(_at);
        _at = _bytes.size();
        return left;
    }
    // How many things follow, each of `smallest` bytes or more: refused when what
    // is left could not hold them, before anybody makes room for them. A division,
    // because the product does not fit the web's and armv7's 32-bit size: what was
    // left of it once it wrapped was small enough to pass.
    std::size_t count(std::size_t smallest) {
        const std::uint32_t many = u32();
        if (!_ok || many > (_bytes.size() - _at) / smallest) {
            _ok = false;
            return 0;
        }
        return many;
    }

    // What was read says something it may not.
    void refuse() { _ok = false; }

    [[nodiscard]] std::size_t at() const { return _at; }
    // Whether every read fitted, and whether they read exactly all of it.
    [[nodiscard]] bool ok() const { return _ok; }
    [[nodiscard]] bool whole() const { return _ok && _at == _bytes.size(); }

private:
    bool take(std::size_t count) {
        RMP_INVARIANT(_at <= _bytes.size(), "a reader is inside what it reads");
        if (!_ok || count > _bytes.size() - _at) {
            _ok = false;
            return false;
        }
        _at += count;
        return true;
    }
    [[nodiscard]] std::uint32_t two(std::size_t at) const {
        return static_cast<std::uint32_t>(_bytes[at]) |
            (static_cast<std::uint32_t>(_bytes[at + 1]) << 8);
    }

    std::span<const unsigned char> _bytes;
    std::size_t _at = 0;
    bool _ok = true;
};

} // namespace rmp::detail
