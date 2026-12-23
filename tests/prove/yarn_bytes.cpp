// A compiled dialogue, which is a file and may say anything.
#include "prove.h"
#include "rmp/dialogue/yarn_bytes.cpp"

// A compiled dialogue is a file, and a file can say anything: nothing read of it is outside of it.
// PROVES src/rmp/dialogue/yarn_bytes.cpp: Reader, u32, f32, str, count
// WITH TEXT 24 UNWIND 26
// BREAKS src/rmp/dialogue/yarn_bytes.cpp: `n > (_b.size() - _at) / smallest` -> `static_cast<std::size_t>(n) * smallest > _b.size() - _at` ON 32
// BREAKS src/rmp/dialogue/yarn_bytes.cpp: `if (!ok || n > _b.size() - _at) {` -> `if (!ok || n > _b.size()) {`
// BREAKS src/rmp/dialogue/yarn_bytes.cpp: `if (_at + 4 > _b.size()) {` -> `if (_at + 3 > _b.size()) {`
void prove_a_reader_stays_in_its_file() {
    std::uint8_t file[20];
    for (std::uint8_t &b : file) b = any<std::uint8_t>();
    const auto size = any_of<std::size_t>(0, 20);
    rmp::yarn::Reader r(
        std::span<const std::uint8_t>(static_cast<const std::uint8_t *>(file), size));
    for (int reads = 0; reads < 4; ++reads) {
        switch (any_of(0, 3)) {
            case 0:
                r.u32();
                break;
            case 1:
                r.f32();
                break;
            case 2:
                RMP_HOLDS(r.str().size() <= size, "a text of the file");
                break;
            default: {
                const std::size_t smallest = any_of<std::size_t>(1, 40);
                const std::size_t count = r.count(smallest);
                RMP_HOLDS(count <= size / smallest,
                          "as many things as the file has room for");
            }
        }
    }
}
