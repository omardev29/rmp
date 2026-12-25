// ---------------------------------------------------------------------------
// The fonts a game opens, fuzzed: LoadFontFromMemory(), which is what
// rmp::assets::load_font() calls, over stb_truetype and raylib's own reader of a .bdf,
// with raylib's atlas after them.
//
// An input is a byte -- the size to bake, and which letters are asked for -- and then
// the file: a .bdf when it starts like one.
//
// The oracle: whatever the bytes, raylib hands back a font that can be measured and
// drawn with: its default one, or one whose every letter is inside its atlas.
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
#include <span>
#include <string_view>
#include <vector>

namespace {

using rmp::test::fuzz::require;

// A few of each kind load_font() bakes: letters, an accent, a space, a long way off.
constexpr std::array<int, 9> LETTERS = { 32,   'A',  'B',    'g',   '?',
                                         0xE9, 0xF1, 0x20AC, 0x4E00 };

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): libFuzzer's name
extern "C" int LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/) {
    rmp::test::fuzz::initialize();
    // raylib's headless window (PLATFORM=Memory): an atlas is a texture.
    InitWindow(32, 32, "fuzz");
    std::atexit([] { CloseWindow(); });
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
    constexpr std::string_view BDF = "STARTFONT";
    const bool bdf =
        file.size() > BDF.size() && std::equal(BDF.begin(), BDF.end(), file.begin());
    const ::Font font = LoadFontFromMemory(
        bdf ? ".bdf" : ".ttf", file.data(), static_cast<int>(file.size()), pixels,
        asked ? LETTERS.data() : nullptr, asked ? static_cast<int>(LETTERS.size()) : 0);
    require(font.glyphCount > 0 && font.glyphs != nullptr && font.recs != nullptr,
            "a font has letters: its own, or the default's");
    const std::span<const ::Rectangle> places(font.recs,
                                              static_cast<std::size_t>(font.glyphCount));
    for (const ::Rectangle &place : places) {
        require(place.x >= 0 && place.y >= 0 && place.width >= 0 && place.height >= 0,
                "a letter has a place in the atlas");
    }
    const Vector2 measured =
        MeasureTextEx(font, "A?g\xC3\xA9", static_cast<float>(pixels), 1);
    require(!std::isnan(measured.x) && !std::isnan(measured.y), "a text has a size");
    UnloadFont(font);
    return 0;
}
