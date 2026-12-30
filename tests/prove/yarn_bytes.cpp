// A compiled dialogue, which is a file and may say anything.
#include "prove.h"
#include "rmp/dialogue/yarn_bytes.cpp"

// A value and a list are read whatever the bytes say, and are what they may be: a kind there is,
// and no more things than the file has room for.
// PROVES src/rmp/dialogue/yarn_bytes.cpp: Reader, str, value, strings
// WITH TEXT 24 ITEMS 6 UNWIND 26
// BREAKS src/rmp/dialogue/yarn_bytes.cpp: `if (k > static_cast<std::uint32_t>(Kind::BOOL)) {` -> `if (k > 100) {`
// BREAKS src/rmp/dialogue/yarn_bytes.cpp: `std::vector<std::string> list(count(4));` -> `std::vector<std::string> list(u32());`
void prove_what_is_read_of_a_dialogue_is_what_it_may_be() {
    std::uint8_t file[20];
    for (std::uint8_t &b : file) b = any<std::uint8_t>();
    const auto size = any_of<std::size_t>(0, 20);
    rmp::yarn::Reader r(
        std::span<const std::uint8_t>(static_cast<const std::uint8_t *>(file), size));
    if (any<bool>()) {
        const rmp::yarn::Value v = r.value();
        RMP_HOLDS(v.kind <= rmp::yarn::Kind::BOOL, "a kind there is");
        RMP_HOLDS(v.text.size() <= size, "a text of the file");
    } else {
        const auto list = r.strings();
        RMP_HOLDS(list.size() <= size / 4, "as many as there is room for");
    }
}
