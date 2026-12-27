// ---------------------------------------------------------------------------
// The fonts a game opens, fuzzed: LoadFontFromMemory(), which is what
// rmp::assets::load_font() calls, over stb_truetype and raylib's own reader of a .bdf,
// with raylib's atlas after them; and LoadFont(), over its reader of a .fnt.
//
// An input is a byte -- the size to bake, and which letters are asked for -- and then
// the file: a .bdf or a .fnt when it starts like one. A .fnt is only read from a file,
// and its letters are in others: it finds two pictures beside it, 0.png and 1.png.
//
// The oracle: whatever the bytes, raylib hands back a font that can be measured and
// drawn with -- its default one, or one whose every letter is inside its atlas -- or,
// of a .fnt alone, none.
//
// stb_truetype says of itself that it checks no offset of a file, and that it is not
// for a font you do not trust. Ours does (thirdparty/raylib/PATCHES.md): this is what
// holds it to that.
//
//   bash tools/fuzz.sh replay font         every committed input, once
//   bash tools/fuzz.sh run font 60         a minute of libFuzzer
// ---------------------------------------------------------------------------

#include "harness.h"

#include <raylib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using rmp::test::fuzz::require;

// A few of each kind load_font() bakes: letters, an accent, a space, a long way off.
constexpr std::array<int, 9> LETTERS = { 32,   'A',  'B',    'g',   '?',
                                         0xE9, 0xF1, 0x20AC, 0x4E00 };

// Where the .fnt is, and the two pictures it can name.
struct Pages {
    std::filesystem::path folder;
};
Pages pages;

void remove_pages() {
    std::error_code error;
    std::filesystem::remove_all(pages.folder, error);
}

void make_pages() {
    std::error_code error;
    pages.folder = std::filesystem::temp_directory_path(error) /
        ("rmp-fuzz-font-" + std::to_string(rmp::test::fuzz::detail::process_id()));
    std::filesystem::create_directories(pages.folder, error);
    std::atexit(remove_pages);
    const ::Image page = GenImageChecked(32, 32, 4, 4, WHITE, BLACK);
    for (const std::string_view name : { "0.png", "1.png" }) {
        require(ExportImage(page, (pages.folder / name).string().c_str()),
                "a page is written");
    }
    UnloadImage(page);
}

bool starts_with(std::span<const std::uint8_t> file, std::string_view word) {
    return file.size() > word.size() &&
        std::equal(word.begin(), word.end(), file.begin());
}

::Font load_fnt(std::span<const std::uint8_t> file) {
    const std::filesystem::path path = pages.folder / "letters.fnt";
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char *>(file.data()),
               static_cast<std::streamsize>(file.size()));
    return LoadFont(path.string().c_str());
}

::Font load(std::span<const std::uint8_t> file, int pixels, bool asked) {
    if (starts_with(file, "info")) return load_fnt(file);
    return LoadFontFromMemory(starts_with(file, "STARTFONT") ? ".bdf" : ".ttf",
                              file.data(), static_cast<int>(file.size()), pixels,
                              asked ? LETTERS.data() : nullptr,
                              asked ? static_cast<int>(LETTERS.size()) : 0);
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    rmp::test::fuzz::initialize();
    // raylib's headless window (PLATFORM=Memory): an atlas is a texture.
    InitWindow(32, 32, "fuzz");
    std::atexit([] { CloseWindow(); });
    make_pages();
    return 0;
}

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    const std::span<const std::uint8_t> input = rmp::test::fuzz::input({ data, size });
    if (input.empty()) return 0;
    // A buffer of its own, aligned as the loaders' are, with nothing after its end.
    const std::vector<std::uint8_t> file(input.begin() + 1, input.end());
    const int pixels = 4 + input[0] % 29;
    // Or none, which is raylib's 95 of ASCII.
    const bool asked = (input[0] & 0x80U) != 0;
    const ::Font font = load(file, pixels, asked);
    if (font.texture.id == 0) {
        require(starts_with(file, "info") && font.glyphs == nullptr &&
                    font.recs == nullptr,
                "only a .fnt can be no font, and then it is nothing at all");
        return 0;
    }
    require(font.glyphCount > 0 && font.glyphs != nullptr && font.recs != nullptr,
            "a font has letters: its own, or the default's");
    const std::span<const ::Rectangle> places(font.recs,
                                              static_cast<std::size_t>(font.glyphCount));
    for (const ::Rectangle &place : places) {
        require(place.x >= 0 && place.y >= 0 && place.width >= 0 && place.height >= 0 &&
                    place.x + place.width <= static_cast<float>(font.texture.width) &&
                    place.y + place.height <= static_cast<float>(font.texture.height),
                "a letter has a place in the atlas");
    }
    const Vector2 measured =
        MeasureTextEx(font, "A?g\xC3\xA9", static_cast<float>(pixels), 1);
    require(!std::isnan(measured.x) && !std::isnan(measured.y), "a text has a size");
    UnloadFont(font);
    return 0;
}
