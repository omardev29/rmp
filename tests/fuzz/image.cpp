// ---------------------------------------------------------------------------
// The pictures raylib opens for a game, fuzzed: LoadImageFromMemory(), which is what
// rmp::assets hands a file of resources/ and an rres pack a chunk of its own, over
// stb_image, qoi.h and raylib's DDS reader. The formats are the ones the .toml leaves
// on by default ([raylib.formats] in rmp.toml).
//
// An input is a byte that picks the format, as the file's name does, and then the file.
//
// The oracle: whatever the bytes, there is no picture, or there is one with a size, a
// format raylib knows and every pixel that size says, down to its last mipmap -- which
// is what LoadTextureFromImage() reads, with no question asked.
//
// Not fuzzed: what a picture costs. A header of a few bytes may say 20 000 by 20 000,
// and the memory and the time of that are what it asks for.
//
//   bash tools/fuzz.sh replay image        every committed input, once
//   bash tools/fuzz.sh run image 60        a minute of libFuzzer
// ---------------------------------------------------------------------------

#include "harness.h"

#include <raylib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using rmp::test::fuzz::require;

constexpr std::uint64_t MAX_PIXELS = 1U << 21;

std::uint32_t at(std::span<const std::uint8_t> file, std::size_t offset, int bytes,
                 bool big_endian) {
    std::uint32_t out = 0;
    for (int i = 0; i < bytes; ++i) {
        const std::size_t k =
            offset + static_cast<std::size_t>(big_endian ? i : bytes - 1 - i);
        out = (out << 8U) | (k < file.size() ? file[k] : 0U);
    }
    return out;
}

// How many pixels the header says, whatever the format was asked for: stb_image reads
// what is there and not what the name says.
bool says_too_many(std::span<const std::uint8_t> file) {
    const auto many = [](std::uint64_t width, std::uint64_t height) {
        return width * height > MAX_PIXELS;
    };
    const auto starts = [&](std::string_view magic) {
        return file.size() >= magic.size() &&
            std::equal(magic.begin(), magic.end(), file.begin(),
                       [](char a, auto b) { return static_cast<std::uint8_t>(a) == b; });
    };
    if (starts("GIF")) return many(at(file, 6, 2, false), at(file, 8, 2, false));
    if (starts("qoif")) return many(at(file, 4, 4, true), at(file, 8, 4, true));
    if (starts("DDS ")) return many(at(file, 12, 4, false), at(file, 16, 4, false));
    if (starts("BM")) {
        const auto side = [](std::uint32_t n) { return n > 1U << 31U ? 0U - n : n; };
        return many(side(at(file, 18, 4, false)), side(at(file, 22, 4, false)));
    }
    return many(at(file, 16, 4, true), at(file, 20, 4, true)); // PNG
}

// Every byte raylib would hand to the GPU, read: a picture shorter than it says is a
// read past its end, which ASan sees.
void read_all(const ::Image &image) {
    int width = image.width;
    int height = image.height;
    std::size_t offset = 0;
    for (int level = 0; level < image.mipmaps; ++level) {
        offset += static_cast<std::size_t>(GetPixelDataSize(width, height, image.format));
        width = std::max(width / 2, 1);
        height = std::max(height / 2, 1);
    }
    const std::span<const std::uint8_t> pixels(
        static_cast<const std::uint8_t *>(image.data), offset);
    std::uint8_t sum = 0;
    for (const std::uint8_t byte : pixels) sum = static_cast<std::uint8_t>(sum ^ byte);
    volatile std::uint8_t sink = sum;
    (void)sink;
}

void check(const ::Image &image) {
    if (image.data != nullptr) {
        require(image.width > 0 && image.height > 0, "a picture has a size");
        require(image.mipmaps > 0, "a picture has a level");
        require(image.format >= PIXELFORMAT_UNCOMPRESSED_GRAYSCALE &&
                    image.format <= PIXELFORMAT_COMPRESSED_ASTC_8x8_RGBA,
                "a picture has a format raylib knows");
        read_all(image);
    }
    UnloadImage(image);
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    rmp::test::fuzz::initialize();
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const std::span<const std::uint8_t> input = rmp::test::fuzz::input({ data, size });
    if (input.empty()) return 0;
    constexpr std::array<std::string_view, 5> FORMATS = { ".png", ".gif", ".bmp", ".qoi",
                                                          ".dds" };
    // A buffer of its own, aligned as the loaders' are, with nothing after its end.
    const std::vector<std::uint8_t> file(input.begin() + 1, input.end());
    if (says_too_many(file)) return 0;
    const auto length = static_cast<int>(file.size());
    const std::string format(FORMATS.at(input[0] % FORMATS.size()));
    check(LoadImageFromMemory(format.c_str(), file.data(), length));
    // A GIF whole: the frames one under the other, in one buffer.
    int frames = 0;
    ::Image strip = LoadImageAnimFromMemory(".gif", file.data(), length, &frames);
    if (strip.data != nullptr) {
        require(frames > 0, "a moving picture has a frame");
        strip.height *= frames;
    }
    check(strip);
    return 0;
}
