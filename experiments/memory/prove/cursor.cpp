// For ANY bytes (0 to 12 of them) and ANY six reads in any order: no read outside the bytes, no overflow.
#include "../../tree/src/rmp/assets/aseprite.cpp"
unsigned char nondet_uchar(); unsigned nondet_uint();
int main() {
    unsigned char bytes[12];
    for (int i = 0; i < 12; ++i) bytes[i] = nondet_uchar();
    const std::size_t n = nondet_uint(); __ESBMC_assume(n <= 12);
    rmp::animation::detail::Cursor c(std::span<const unsigned char>(bytes, n));
    for (int step = 0; step < 6; ++step) {
        const std::size_t before = c.at();
        switch (nondet_uint() % 7) {
        case 0: c.u8(); break;
        case 1: c.u16(); break;
        case 2: c.u32(); break;
        case 3: { const int v = c.s16(); __ESBMC_assert(v >= -32768 && v <= 32767, "an s16"); break; }
        case 4: c.s32(); break;
        case 5: c.skip(nondet_uint()); break;
        case 6: { const auto t = c.text(); __ESBMC_assert(t.size() <= n, "a text inside the bytes"); break; }
        }
        __ESBMC_assert(c.at() <= n && c.at() >= before, "never past the end, never back");
    }
    return 0;
}
