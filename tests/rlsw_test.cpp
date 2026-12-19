// ---------------------------------------------------------------------------
// raylib's software renderer, the one every headless picture is drawn with:
// the CI screenshots, the render check, and every e2e golden.
//
// Its nearest-texel lookup clamps u and v to 0..1 and multiplies by the size,
// so the far edge, u or v of exactly 1, was texel `width`: one past the row.
// On any row but the last that is the next row's first texel, the wrong
// colour; on the last it is past the end of the picture.
// tests/e2e/games/07_platformer.e2e found it, as AddressSanitizer reading past
// a bat's sprite sheet drawn at the edge of its frame: nothing had drawn a bat
// under ASan before -- the platformer's bot plays its levels without drawing
// them. The fix is in thirdparty/raylib/src/external/rlsw.h (PATCHES.md); the
// lookup is called through tests/rlsw_sample.c, because rlsw.h is C.
//
// And two patches of ours for speed, each exact (PATCHES.md): the clip hands
// back a polygon inside every plane unclipped, and the standard alpha blend
// writes an opaque source and leaves a clear one's pixel without reading it.
// Squares are drawn through the same file and their pixels read back.
// ---------------------------------------------------------------------------

#include "doctest.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

extern "C" int rmp_test_rlsw_nearest(const unsigned char *rgba, int width, int height,
                                     float u, float v, float out[4]);
extern "C" int rmp_test_rlsw_quads(int width, int height, const unsigned char *texture,
                                   int texture_width, int texture_height,
                                   const int *scissor, const float *quads, int count,
                                   unsigned char *out);

namespace {

// 2 x 2, RGBA: red, green on the top row; blue, white below.
constexpr auto TEXELS = std::to_array<unsigned char>(
    { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255 });

struct Rgb {
    float r, g, b;
};

Rgb sample(float u, float v) {
    std::array<float, 4> out{};
    REQUIRE(rmp_test_rlsw_nearest(TEXELS.data(), 2, 2, u, v, out.data()) == 1);
    return { out[0], out[1], out[2] };
}

bool is(Rgb got, Rgb want) {
    return got.r == want.r && got.g == want.g && got.b == want.b;
}

constexpr Rgb RED_TEXEL{ 1, 0, 0 };
constexpr Rgb GREEN_TEXEL{ 0, 1, 0 };
constexpr Rgb BLUE_TEXEL{ 0, 0, 1 };
constexpr Rgb WHITE_TEXEL{ 1, 1, 1 };

// The frame tests/rlsw_sample.c draws quads on, 16 x 16, cleared to black.
constexpr int FRAME = 16;

struct Quad {
    float x0, y0, x1, y1; // pixels, y down
    float u0, v0, u1, v1;
    float r, g, b, a; // 0..255
};

using Pixel = std::array<int, 4>;

class Frame {
public:
    explicit Frame(std::span<const Quad> quads,
                   std::span<const unsigned char> texture = {}, int texture_width = 0,
                   std::optional<std::array<int, 4>> scissor = std::nullopt) {
        std::vector<float> flat;
        for (const Quad &q : quads) {
            flat.insert(
                flat.end(),
                { q.x0, q.y0, q.x1, q.y1, q.u0, q.v0, q.u1, q.v1, q.r, q.g, q.b, q.a });
        }
        const int texture_height = texture_width > 0
            ? static_cast<int>(texture.size()) / (texture_width * 4)
            : 0;
        drawn = rmp_test_rlsw_quads(
                    FRAME, FRAME, texture.empty() ? nullptr : texture.data(),
                    texture_width, texture_height, scissor ? scissor->data() : nullptr,
                    flat.data(), static_cast<int>(quads.size()), _rgba.data()) == 1;
    }
    bool drawn = false;
    [[nodiscard]] Pixel at(int x, int y) const {
        const std::size_t i =
            ((static_cast<std::size_t>(y) * FRAME) + static_cast<std::size_t>(x)) * 4;
        return { _rgba[i], _rgba[i + 1], _rgba[i + 2], _rgba[i + 3] };
    }
    // Every pixel in [x0, x1) x [y0, y1) is `inside`, and every other one `outside`.
    [[nodiscard]] bool only(int x0, int y0, int x1, int y1, Pixel inside,
                            Pixel outside) const {
        for (int y = 0; y < FRAME; ++y) {
            for (int x = 0; x < FRAME; ++x) {
                const bool in = x >= x0 && x < x1 && y >= y0 && y < y1;
                if (at(x, y) != (in ? inside : outside)) return false;
            }
        }
        return true;
    }

private:
    std::array<unsigned char, static_cast<std::size_t>(FRAME * FRAME * 4)> _rgba{};
};

constexpr Pixel BLACK_PIXEL{ 0, 0, 0, 255 };
constexpr Pixel RED_PIXEL{ 255, 0, 0, 255 };

} // namespace

TEST_SUITE("rlsw: the software renderer") {
    TEST_CASE("nearest sampling inside the texture finds the texel under it") {
        CHECK(is(sample(0.25f, 0.25f), RED_TEXEL));
        CHECK(is(sample(0.75f, 0.25f), GREEN_TEXEL));
        CHECK(is(sample(0.25f, 0.75f), BLUE_TEXEL));
        CHECK(is(sample(0.75f, 0.75f), WHITE_TEXEL));
    }

    TEST_CASE("the far edge, u or v of exactly 1, is the edge texel") {
        // The top row's right edge: it was the bottom row's first texel.
        CHECK(is(sample(1.0f, 0.25f), GREEN_TEXEL));
        // The bottom row: it was past the end of the texture.
        CHECK(is(sample(0.25f, 1.0f), BLUE_TEXEL));
        CHECK(is(sample(1.0f, 1.0f), WHITE_TEXEL));
    }

    TEST_CASE("past either edge clamps, as the texture is set to") {
        CHECK(is(sample(-1.0f, -1.0f), RED_TEXEL));
        CHECK(is(sample(2.0f, 0.25f), GREEN_TEXEL));
        CHECK(is(sample(2.0f, 2.0f), WHITE_TEXEL));
    }

    // The clip (thirdparty/raylib/PATCHES.md): a polygon inside every plane --
    // the screen's and, when it is on, the scissor's -- is drawn without being
    // clipped, and one that is not is clipped as before.
    TEST_CASE("a quad on the screen and one across its edge are drawn where they are") {
        const std::array quads{
            Quad{ -4, 2, 4, 6, 0, 0, 1, 1, 255, 0, 0, 255 },
        };
        const Frame across(quads);
        REQUIRE(across.drawn);
        CHECK(across.only(0, 2, 4, 6, RED_PIXEL, BLACK_PIXEL));

        const std::array inside{
            Quad{ 8, 8, 12, 12, 0, 0, 1, 1, 255, 0, 0, 255 },
        };
        const Frame on(inside);
        REQUIRE(on.drawn);
        CHECK(on.only(8, 8, 12, 12, RED_PIXEL, BLACK_PIXEL));
    }

    TEST_CASE("a quad on the screen is still cut by the scissor") {
        // The scissor is x 4..12 of the whole height (GL counts from the bottom
        // left); the quad is inside the screen -- clear of its edges, whose
        // planes are exclusive -- so only the scissor's planes can cut it.
        const std::array quads{
            Quad{ 1, 4, 15, 8, 0, 0, 1, 1, 255, 0, 0, 255 },
        };
        const Frame cut(quads, {}, 0, std::array{ 4, 0, 8, FRAME });
        REQUIRE(cut.drawn);
        CHECK(cut.only(4, 4, 12, 8, RED_PIXEL, BLACK_PIXEL));
    }

    // The blend (PATCHES.md): with raylib's BLEND_ALPHA, a texel of alpha 1 is
    // written as it is and one of alpha 0 leaves the pixel, without reading it
    // -- exactly what a*src + (1 - a)*dst gives -- and anything between blends.
    TEST_CASE(
        "an opaque texel is the texel, a clear one leaves the pixel, a half one blends") {
        // 3 x 1: opaque red, clear green, half blue.
        constexpr auto TEXTURE = std::to_array<unsigned char>(
            { 255, 0, 0, 255, 0, 255, 0, 0, 0, 0, 255, 128 });
        const std::array quads{
            Quad{ 0, 0, 12, 4, 0, 0, 1, 1, 255, 255, 255, 255 },
        };
        const Frame frame(quads, TEXTURE, 3);
        REQUIRE(frame.drawn);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) CHECK(frame.at(x, y) == RED_PIXEL);
            for (int x = 4; x < 8; ++x) CHECK(frame.at(x, y) == BLACK_PIXEL);
            for (int x = 8; x < 12; ++x) {
                const Pixel half = frame.at(x, y);
                CHECK(half[0] == 0);
                CHECK(half[1] == 0);
                CHECK(half[2] >= 127);
                CHECK(half[2] <= 129);
            }
            for (int x = 12; x < FRAME; ++x) CHECK(frame.at(x, y) == BLACK_PIXEL);
        }
        CHECK(frame.at(0, 4) == BLACK_PIXEL);
    }
}
