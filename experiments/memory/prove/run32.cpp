#include "rmp/dialogue/yarn.h"
#include <cstdio>
#include <new>
#include <stdexcept>
int main() {
    std::vector<std::uint8_t> b; auto u32 = [&](std::uint32_t v) { for (int k = 0; k < 4; ++k) b.push_back(static_cast<std::uint8_t>(v >> (8 * k))); };
    u32(0x4E524159); u32(1); u32(0x80000000u); for (int i = 0; i < 40; ++i) b.push_back(0);     // a file of 52 bytes that says it has 2147483648 nodes
    try { std::printf("size_t of %zu bits: %s\n", sizeof(std::size_t) * 8, rmp::yarn::from_bytes(b) ? "accepted" : "refused, as it should be"); }
    catch (const std::exception &e) { std::printf("size_t of %zu bits: an exception the framework says it never throws: %s\n", sizeof(std::size_t) * 8, e.what()); }
}
