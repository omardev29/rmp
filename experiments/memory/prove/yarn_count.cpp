// Reader::count(): a count it accepts fits in the bytes that are left. The class is cut from src/rmp/dialogue/yarn_bytes.cpp, unchanged.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> b) : _b(b) {}
    bool ok = true;

    std::uint32_t u32() {
        if (_at + 4 > _b.size()) {
            ok = false;
            return 0;
        }
        std::uint32_t v = 0;
        for (int k = 0; k < 4; ++k) v |= static_cast<std::uint32_t>(_b[_at++]) << (8 * k);
        return v;
    }
    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }
    float f32() {
        const std::uint32_t bits = u32();
        float v = 0;
        std::memcpy(&v, &bits, sizeof v);
        return v;
    }
    std::string str() {
        const std::uint32_t n = u32();
        if (!ok || n > _b.size() - _at) {
            ok = false;
            return {};
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes as chars
        std::string s(reinterpret_cast<const char *>(_b.data() + _at), n);
        _at += n;
        return s;
    }
    // A count, refused when the bytes left could not hold that many items.
    std::size_t count(std::size_t smallest) {
        const std::uint32_t n = u32();
        if (!ok || static_cast<std::size_t>(n) * smallest > _b.size() - _at) {
            ok = false;
            return 0;
        }
        return n;
    }
    [[nodiscard]] bool at_end() const { return _at == _b.size(); }

private:
    std::span<const std::uint8_t> _b;
    std::size_t _at = 0;
};

unsigned char nondet_uchar();
int main() {
    unsigned char bytes[16];
    for (int i = 0; i < 16; ++i) bytes[i] = nondet_uchar();
    Reader r(std::span<const std::uint8_t>(bytes, 16));
    const std::size_t n = r.count(24);                    // as code() asks
    __ESBMC_assert(n <= 16 / 24 + 1, "no more items than bytes for them");
    return 0;
}
