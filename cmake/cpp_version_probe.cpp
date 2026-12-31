// What cmake/cpp_version.cmake compiles before anything else: of C++20 what rmp is written
// with, and of each later one what a game chooses it for.

#include <algorithm>
#include <concepts>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

enum class Side : std::uint8_t { LEFT, RIGHT };

struct Options {
    int width = 0;
    Side side = Side::LEFT;
    bool operator==(const Options &) const = default;
};

template <class T>
concept Number = std::integral<T> || std::floating_point<T>;

constexpr int side_of(Side side) { return side == Side::RIGHT ? 1 : 0; }

template <Number T> T largest(std::span<const T> all) {
    const auto found = std::ranges::max_element(all);
    return found == all.end() ? T{} : *found;
}

} // namespace

int cpp20(std::vector<Options> &all, std::string_view name) {
    std::ranges::sort(all, {}, &Options::width);
    const auto found = std::ranges::find(all, 3, &Options::width);
    const std::vector<int> numbers{ 1, 2, 3 };
    return side_of(Side::RIGHT) + largest(std::span<const int>(numbers)) +
        static_cast<int>(name.starts_with("a")) +
        static_cast<int>(found != all.end() &&
                         *found == Options{ .width = 3, .side = Side::LEFT });
}

#if __cplusplus > 202002L || (defined(_MSVC_LANG) && _MSVC_LANG > 202002L)
#include <expected>

std::expected<int, std::string> cpp23(bool right) {
    if (!right) return std::unexpected("wrong");
    return 23;
}
#endif
