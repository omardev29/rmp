// The Huffman table from ANY code lengths a stream can spell (0..15), COUNT of them: every write inside its 288 entries.
#include "../../tree/src/rmp/assets/aseprite.cpp"
unsigned char nondet_uchar(); unsigned nondet_uint();
#ifndef COUNT
#define COUNT 32
#endif
int main() {
    std::uint8_t lengths[COUNT];
    for (int i = 0; i < COUNT; ++i) { lengths[i] = nondet_uchar(); __ESBMC_assume(lengths[i] <= 15); }
    rmp::animation::detail::Table t;
    rmp::animation::detail::build(t, std::span<const std::uint8_t>(lengths, COUNT));
    __ESBMC_assert(t.count >= 0 && t.count <= COUNT, "as many codes as symbols, at most");
    return 0;
}
