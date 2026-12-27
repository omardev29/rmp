// ---------------------------------------------------------------------------
// raylib's decoders on a file that is wrong, or only unusual: what our patches to
// stb_truetype, stb_image, stb_vorbis and raylib's DDS reader promise
// (thirdparty/raylib/PATCHES.md), each on the smallest file that asks for it.
//
// tests/fuzz/{image,font,sound}.cpp look for what nobody thought of; this is what they
// found, and what reading them found, said one by one. The files are
// tests/fixtures/decoders/'s, made for this. A read past the end of one is ASan's to
// see: each is handed over in a buffer of exactly its size.
// ---------------------------------------------------------------------------

#include <doctest.h>

#include <raylib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

Bytes fixture(std::string_view name) {
    std::ifstream file(std::filesystem::path(RMP_TEST_FIXTURES "decoders") / name,
                       std::ios::binary);
    REQUIRE(file.good());
    return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
}

// raylib says each wrong file in the log, and there are thousands of them here.
struct Quiet {
    Quiet() { SetTraceLogLevel(LOG_NONE); }
    ~Quiet() { SetTraceLogLevel(LOG_INFO); }
    Quiet(const Quiet &) = delete;
    Quiet &operator=(const Quiet &) = delete;
};

struct Letters {
    bool are_none = true;
    std::vector<int> codes;
    int with_a_picture = 0;
};

Letters letters_of(const Bytes &file, std::span<const int> asked) {
    int count = 0;
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's array, given back below with its size
    ::GlyphInfo *made =
        LoadFontData(file.data(), static_cast<int>(file.size()), 32,
                     asked.empty() ? nullptr : asked.data(),
                     static_cast<int>(asked.size()), FONT_DEFAULT, &count);
    Letters out;
    if (made != nullptr) {
        out.are_none = false;
        for (const ::GlyphInfo &glyph :
             std::span(made, static_cast<std::size_t>(count))) {
            out.codes.push_back(glyph.value);
            out.with_a_picture += glyph.image.data != nullptr ? 1 : 0;
        }
    } else {
        CHECK(count == 0);
    }
    UnloadFontData(made, count);
    return out;
}

void put32(Bytes &bytes, std::uint32_t value) {
    for (int i = 0; i < 4; ++i)
        bytes.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

void put_text(Bytes &bytes, std::string_view text) {
    for (const char c : text) bytes.push_back(static_cast<std::uint8_t>(c));
}

// A DDS of DXT1: blocks of 4 by 4 pixels, eight bytes each, `blocks` of them.
Bytes dxt1(std::uint32_t width, std::uint32_t height, std::uint32_t levels, int blocks) {
    Bytes out = { 'D', 'D', 'S', ' ' };
    for (const std::uint32_t field : { 124U, 0x1007U, height, width, 0U, 0U, levels })
        put32(out, field);
    out.resize(out.size() + 44);
    for (const std::uint32_t field :
         { 32U, 4U, 0x31545844U, 0U, 0U, 0U, 0U, 0U, 0x1000U, 0U, 0U, 0U, 0U })
        put32(out, field);
    out.resize(out.size() + static_cast<std::size_t>(blocks) * 8, 0x55);
    return out;
}

::Image opened(const std::string &kind, const Bytes &file) {
    return LoadImageFromMemory(kind.c_str(), file.data(), static_cast<int>(file.size()));
}

struct Size {
    int width = 0;
    int height = 0;
};

// How many of these letters are not in the atlas made of them as they were. Each is of a
// shade of its own, so a pixel says whose it is.
int letters_spoiled(std::span<const Size> sizes, int font_size) {
    std::vector<Bytes> shades;
    std::vector<::GlyphInfo> letters;
    for (const Size &size : sizes) {
        const std::size_t pixels =
            static_cast<std::size_t>(size.width) * static_cast<std::size_t>(size.height);
        shades.emplace_back(pixels, static_cast<std::uint8_t>(shades.size() + 1));
        ::GlyphInfo letter{};
        letter.image = { .data = shades.back().data(),
                         .width = size.width,
                         .height = size.height,
                         .mipmaps = 1,
                         .format = PIXELFORMAT_UNCOMPRESSED_GRAYSCALE };
        letters.push_back(letter);
    }
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's array, given back below
    ::Rectangle *made = nullptr;
    const ::Image atlas = GenImageFontAtlas(
        letters.data(), &made, static_cast<int>(letters.size()), font_size, 4, 0);
    REQUIRE(atlas.data != nullptr);
    // White, and how much of it: a byte each.
    const std::span<const std::uint8_t> pixels(
        static_cast<const std::uint8_t *>(atlas.data),
        static_cast<std::size_t>(atlas.width) * static_cast<std::size_t>(atlas.height) *
            2);
    int spoiled = 0;
    for (std::size_t i = 0; const ::Rectangle &place : std::span(made, letters.size())) {
        const int left = static_cast<int>(place.x);
        const int top = static_cast<int>(place.y);
        bool whole =
            left + sizes[i].width <= atlas.width && top + sizes[i].height <= atlas.height;
        for (int y = top; whole && y < top + sizes[i].height; ++y)
            for (int x = left; x < left + sizes[i].width; ++x)
                if (pixels[static_cast<std::size_t>(y * atlas.width + x) * 2 + 1] !=
                    i + 1)
                    whole = false;
        spoiled += whole ? 0 : 1;
        ++i;
    }
    MemFree(made);
    UnloadImage(atlas);
    return spoiled;
}

} // namespace

TEST_SUITE("decoders") {
    TEST_CASE("a font gives the letters it has of the ones asked for") {
        for (const std::string_view name : { "letters.ttf", "letters.otf" }) {
            CAPTURE(name);
            const Bytes file = fixture(name);
            const std::array<int, 5> asked = { 'A', 'B', 'g', 0xE9, 0x4E00 };
            const Letters some = letters_of(file, asked);
            CHECK(some.codes == std::vector<int>{ 'A', 'g', 0xE9 });
            CHECK(some.with_a_picture == 3);
            CHECK(letters_of(file, {}).codes == std::vector<int>{ ' ', 'A', 'g' });
        }
    }

    TEST_CASE("a font with none of the letters asked for is no font") {
        // One of icons, whose pictures are where no letter is, asked for raylib's 95:
        // it came back with an array of none, and the atlas read 95 of it.
        const Bytes file = fixture("icons.ttf");
        CHECK(letters_of(file, {}).are_none);
        const std::array<int, 1> icon = { 0xE000 };
        CHECK(letters_of(file, icon).with_a_picture == 1);
    }

    TEST_CASE("each letter is whole in its font's atlas, whatever its size") {
        // Of a .bdf that says it is of 24 points, at 100 to the inch: its letters are of 40
        // pixels, and the row below was written over them.
        CHECK(letters_spoiled(std::vector<Size>(95, { 20, 40 }), 24) == 0);
        std::vector<Size> mixed;
        mixed.reserve(95);
        for (int i = 0; i < 95; ++i) mixed.push_back({ 3 + i % 17, 5 + i * 7 % 60 });
        CHECK(letters_spoiled(mixed, 16) == 0);
        // One alone, narrower than it is tall, or wider than any other atlas would be.
        CHECK(letters_spoiled(std::array<Size, 1>{ { { 2, 32 } } }, 32) == 0);
        CHECK(letters_spoiled(std::array<Size, 1>{ { { 300, 8 } } }, 8) == 0);
        // And as they always were.
        CHECK(letters_spoiled(std::vector<Size>(95, { 9, 16 }), 16) == 0);
    }

    TEST_CASE("a font cut anywhere is read no further than it goes") {
        const Quiet quiet;
        for (const std::string_view name : { "letters.ttf", "letters.otf" }) {
            const Bytes whole = fixture(name);
            for (std::size_t size = 0; size < whole.size(); ++size) {
                const Bytes cut(whole.begin(),
                                whole.begin() + static_cast<std::ptrdiff_t>(size));
                (void)letters_of(cut, {});
            }
        }
    }

    TEST_CASE("a DDS has every byte of its smallest pictures") {
        // 8 by 8, 4 by 4, 2 by 2 and 1 by 1: a block is the least each can be, and the
        // two small ones were counted as a half and an eighth of one.
        const ::Image image = opened(".dds", dxt1(8, 8, 4, 7));
        REQUIRE(image.data != nullptr);
        CHECK(image.mipmaps == 4);
        const std::span<const std::uint8_t> all(
            static_cast<const std::uint8_t *>(image.data), std::size_t{ 7 } * 8);
        CHECK(std::ranges::count(all, 0x55) == 7 * 8);
        UnloadImage(image);
    }

    TEST_CASE(
        "a DDS shorter than it says is no picture, nor one of more levels than it has") {
        const Quiet quiet;
        CHECK(opened(".dds", dxt1(8, 8, 1, 3)).data == nullptr);
        CHECK(opened(".dds", dxt1(8, 8, 4, 6)).data == nullptr);
        CHECK(opened(".dds", dxt1(0, 8, 1, 4)).data == nullptr);
        CHECK(opened(".dds", dxt1(0x10000, 0x10000, 1, 4)).data == nullptr);
        CHECK(opened(".dds", dxt1(4, 4, 4000000000U, 3)).data == nullptr);
        const Bytes whole = dxt1(4, 4, 1, 1);
        for (std::size_t size = 1; size < whole.size(); ++size) {
            const Bytes cut(whole.begin(),
                            whole.begin() + static_cast<std::ptrdiff_t>(size));
            CHECK(opened(".dds", cut).data == nullptr);
        }
        const ::Image image = opened(".dds", dxt1(4, 4, 4000, 3));
        REQUIRE(image.data != nullptr);
        CHECK(image.mipmaps == 3);
        UnloadImage(image);
    }

    TEST_CASE("a GIF's frame that goes back is followed by the one before it") {
        // Two pixels: both red; the left one green, to be given back; the right one
        // blue. The third frame's left pixel is the first's, and it was read from
        // before the first.
        const Bytes file = fixture("back_to_the_frame_before.gif");
        int frames = 0;
        const ::Image strip = LoadImageAnimFromMemory(
            ".gif", file.data(), static_cast<int>(file.size()), &frames);
        REQUIRE(strip.data != nullptr);
        REQUIRE(frames == 3);
        const auto is = [&](std::size_t at, ::Color colour) {
            const ::Color got = GetPixelColor(
                static_cast<unsigned char *>(strip.data) + at * 4, strip.format);
            return got.r == colour.r && got.g == colour.g && got.b == colour.b;
        };
        const ::Color red = { 255, 0, 0, 255 };
        const ::Color green = { 0, 255, 0, 255 };
        const ::Color blue = { 0, 0, 255, 255 };
        CHECK((is(0, red) && is(1, red)));
        CHECK((is(2, green) && is(3, red)));
        CHECK((is(4, red) && is(5, blue)));
        UnloadImage(strip);
    }

    TEST_CASE("a PIC that breaks off is no picture") {
        const Quiet quiet;
        // Its header is right, and says a channel in runs; the run is not there. It
        // was converted all the same, from address 0.
        Bytes file{ 0x53, 0x80, 0xF6, 0x34 };
        file.resize(88, 0);
        for (const char c : std::string_view("PICT")) {
            file.push_back(static_cast<std::uint8_t>(c));
        }
        for (const int byte : { 0, 4, 0, 2, 0, 0, 0, 0, 0, 3, 0, 0, 0, 8, 9, 0xE0 }) {
            file.push_back(static_cast<std::uint8_t>(byte));
        }
        CHECK(opened(".pic", file).data == nullptr);
    }

    TEST_CASE("an HDR of no height is no picture") {
        const Quiet quiet;
        const auto hdr = [](std::string_view size) {
            Bytes file;
            for (const std::string_view part :
                 { std::string_view("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n"), size,
                   std::string_view("\n\x0A\x14\x1E\x80") }) {
                for (const char c : part) file.push_back(static_cast<std::uint8_t>(c));
            }
            return file;
        };
        CHECK(opened(".hdr", hdr("-Y 0 +X 1")).data == nullptr);
        const ::Image whole = opened(".hdr", hdr("-Y 1 +X 1"));
        CHECK(whole.data != nullptr);
        UnloadImage(whole);
    }

    TEST_CASE("a letter made of itself, and letters no atlas can hold, are none") {
        const Quiet quiet;
        const std::array<int, 3> asked = { 'A', 'g', 0xE9 };
        CHECK(letters_of(fixture("made_of_itself.ttf"), asked).codes.size() == 3);
        CHECK(letters_of(fixture("one_unit_high.ttf"), asked).with_a_picture == 0);
    }

    TEST_CASE("a sound has no more samples than its file can hold") {
        // An RF64 of 64 frames of two channels that says it has 2^31 + 16: 8 GB, or on 32
        // bits a buffer of 64 bytes for the 256 there are.
        Bytes wav;
        put_text(wav, "RF64");
        put32(wav, 0xFFFFFFFFU);
        put_text(wav, "WAVEds64");
        for (const std::uint32_t field : { 28U, 328U, 0U, 256U, 0U, 0x80000010U, 0U, 0U })
            put32(wav, field);
        put_text(wav, "fmt ");
        for (const std::uint32_t field : { 16U, 0x20001U, 8000U, 32000U, 0x100004U })
            put32(wav, field);
        put_text(wav, "data");
        put32(wav, 0xFFFFFFFFU);
        wav.resize(wav.size() + 256);
        const Wave small =
            LoadWaveFromMemory(".wav", wav.data(), static_cast<int>(wav.size()));
        CHECK(small.data != nullptr);
        CHECK(small.frameCount <= 2 * wav.size());
        UnloadWave(small);
        // Its last page says 2^31 + 16 frames of two channels, which times two were 32.
        const Bytes ogg = fixture("says_too_much.ogg");
        const Wave wave =
            LoadWaveFromMemory(".ogg", ogg.data(), static_cast<int>(ogg.size()));
        CHECK(wave.data != nullptr);
        CHECK(wave.channels == 2);
        CHECK(wave.frameCount <= 4096 * ogg.size());
        UnloadWave(wave);
    }

    TEST_CASE("an OGG cut anywhere is read no further than it goes, and leaves nothing") {
        const Quiet quiet;
        const Bytes whole = fixture("tone.ogg");
        for (std::size_t size = 1; size < whole.size(); size += 13) {
            const Bytes cut(whole.begin(),
                            whole.begin() + static_cast<std::ptrdiff_t>(size));
            const Wave wave =
                LoadWaveFromMemory(".ogg", cut.data(), static_cast<int>(cut.size()));
            UnloadWave(wave);
        }
        const Wave wave =
            LoadWaveFromMemory(".ogg", whole.data(), static_cast<int>(whole.size()));
        CHECK(wave.frameCount > 0);
        UnloadWave(wave);
    }
}
