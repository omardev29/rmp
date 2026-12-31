// ===========================================================================
// tests/ui_render_test.cpp — rmp::ui on a real GPU.
//
//   cmake --preset debug -DBUILD_UI_TESTS=ON
//   cmake --build --preset debug --target ui_render_test
//   ./build/debug/ui_render_test        (CI: xvfb-run -a, Mesa's llvmpipe)
//
// Everything else the interface does is checked with no window at all:
// tests/ui_layout_test.cpp and the unit tests lay it out headless, and the
// examples job draws it with raylib's software renderer. What overlay()'s
// backdrop draws cannot be checked either way -- the software renderer has
// no shaders, and the blur is a shader -- so this opens a hidden window on a
// real OpenGL, draws, and reads the pixels back.
//
// The blur's shader is built here in every dialect it ships in: GLSL ES 1.00
// (OpenGL ES 2.0, WebGL 1), ES 3.00 (ES 3.0, WebGL 2) and 330 (the desktop).
// Mesa takes ES shaders under the desktop context raylib opens, as long as
// both halves of a program are one version (the backdrop brings its own
// vertex shader for that), so the shader a phone or a browser builds is
// compiled, linked and drawn with here first. Measured on 2026-10-11 under
// llvmpipe: both ES pairs build and draw; an ES fragment shader beside
// raylib's 330 vertex shader is refused with "all shaders must use same
// shading language version".
//
// It prints one line per check and PASS or FAILED, and its exit status is the
// verdict: `rmp test ui-render`, and a step of the CI lint job. A picture that
// fails is written next to the binary, in ui-render/: what was drawn, and,
// where the check compared it with something, what was expected and the
// difference between them.
// ===========================================================================

#include "../src/rmp/app/still.h"
#include "../src/rmp/ecs/ecs_internal.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/ui/backdrop.h"
#include "../src/rmp/tilemap/tilemap_internal.h"
#include "../src/rmp/ui/internal.h"
#include "pack_writer.h"

#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#include <rmp/app.h>
#include <rmp/assets.h>
#include <rmp/ecs.h>
#include <rmp/tilemap.h>
#include <rmp/ui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include <random>

namespace {

constexpr int WIDTH = 320;
constexpr int HEIGHT = 180;

struct {
    int failures = 0;
} results;

bool check(bool ok, std::string_view what) {
    std::printf("%s  %.*s\n", ok ? "ok  " : "FAIL", static_cast<int>(what.size()),
                what.data());
    if (!ok) ++results.failures;
    return ok;
}

bool same(Color a, Color b) {
    return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
}

// A picture read back from the screen, unloaded when it goes.
class Shot {
public:
    explicit Shot(::Image image) : _image(image) {}
    Shot(const Shot &) = delete;
    Shot &operator=(const Shot &) = delete;
    Shot(Shot &&other) noexcept : _image(other.take()) {}
    Shot &operator=(Shot &&) = delete;
    ~Shot() { UnloadImage(_image); }

    [[nodiscard]] const ::Image &image() const { return _image; }
    [[nodiscard]] int width() const { return _image.width; }
    [[nodiscard]] int height() const { return _image.height; }
    [[nodiscard]] bool usable() const {
        return _image.width == WIDTH && _image.height == HEIGHT;
    }
    [[nodiscard]] Color at(int x, int y) const { return GetImageColor(_image, x, y); }
    // The grey level along a line through the middle: a row for a split
    // left to right, a column for one top to bottom.
    [[nodiscard]] std::vector<int> line(bool across) const {
        std::vector<int> out;
        const int n = across ? _image.width : _image.height;
        out.reserve(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            out.push_back(across ? at(i, _image.height / 2).r
                                 : at(_image.width / 2, i).r);
        }
        return out;
    }

private:
    // The picture handed over, and none left here to unload.
    ::Image take() noexcept { return std::exchange(_image, ::Image{}); }

    ::Image _image;
};

// The frame as it is now, read back before EndDrawing() swaps it away -- with
// raylib's batch drawn first, or the last of it is missing (CLAUDE.md).
Shot read_back() {
    rlDrawRenderBatchActive();
    return Shot{ LoadImageFromScreen() };
}

// The colour at a fraction of the picture's width and height.
Color colour_at(const Shot &shot, float fx, float fy) {
    return shot.at(static_cast<int>(fx * static_cast<float>(shot.width() - 1)),
                   static_cast<int>(fy * static_cast<float>(shot.height() - 1)));
}

// --- what a failure leaves behind -------------------------------------------

std::string out_dir() {
    std::string dir = std::string(GetApplicationDirectory()) + "ui-render/";
    MakeDirectory(dir.c_str());
    return dir;
}

void save(const Shot &shot, std::string_view name, std::string_view what) {
    const std::string path =
        out_dir() + std::string(name) + "." + std::string(what) + ".png";
    ExportImage(shot.image(), path.c_str());
    std::printf("      wrote %s\n", path.c_str());
}

// Every pixel of two pictures the same; on a failure, the expected, the actual
// and their difference, four times as bright, beside the binary.
bool identical(const Shot &actual, const Shot &expected, std::string_view name) {
    if (actual.width() != expected.width() || actual.height() != expected.height())
        return false;
    int differ = 0;
    ::Image diff = GenImageColor(actual.width(), actual.height(), BLACK);
    for (int y = 0; y < actual.height(); ++y) {
        for (int x = 0; x < actual.width(); ++x) {
            const Color a = actual.at(x, y);
            const Color e = expected.at(x, y);
            if (same(a, e)) continue;
            ++differ;
            const auto scaled = [](int d) {
                return static_cast<unsigned char>(d * 4 > 255 ? 255 : d * 4);
            };
            ImageDrawPixel(&diff, x, y,
                           Color{ scaled(std::abs(a.r - e.r)),
                                  scaled(std::abs(a.g - e.g)),
                                  scaled(std::abs(a.b - e.b)), 255 });
        }
    }
    const Shot difference{ diff };
    if (differ > 0) {
        std::printf("      %d pixels differ\n", differ);
        save(actual, name, "actual");
        save(expected, name, "expected");
        save(difference, name, "diff");
    }
    return differ == 0;
}

// --- the frame, as rmp::app::detail::frame() draws it -----------------------

// Black on the left, white on the right -- or on top and below.
void draw_split(bool across) {
    ClearBackground(BLACK);
    if (across) {
        DrawRectangle(WIDTH / 2, 0, WIDTH - WIDTH / 2, HEIGHT, WHITE);
    } else {
        DrawRectangle(0, HEIGHT / 2, WIDTH, HEIGHT - HEIGHT / 2, WHITE);
    }
}

// One frame: the UI's frame boundary, BeginDrawing(), the backdrop's two
// hooks around what `draw` draws -- the scenes, in an app -- and the picture
// read back before EndDrawing(). The screen holds something else when the
// frame starts, as a back buffer after a swap does: magenta, which no check
// expects to see.
template <class Draw> Shot frame(Draw &&draw) {
    rmp::app::detail::step_delta();
    rmp::ui::detail::begin_frame();
    BeginDrawing();
    ClearBackground(MAGENTA);
    rmp::ui::detail::begin_backdrop();
    draw();
    rmp::ui::detail::finish_backdrop();
    Shot shot = read_back();
    EndDrawing();
    rmp::ui::detail::end_frame();
    return shot;
}

// The split, and an overlay over it with nothing in it.
Shot split_under(const rmp::ui::OverlayOptions &o, bool across) {
    return frame([&] {
        draw_split(across);
        rmp::ui::overlay(o, [] {});
    });
}

// The split, and what the veil of `dim` is: a rectangle of black at that alpha.
Shot split_under_rectangle(unsigned char alpha) {
    return frame([&] {
        draw_split(true);
        DrawRectangle(0, 0, WIDTH, HEIGHT, Color{ 0, 0, 0, alpha });
    });
}

// The theme's transition, for a check that wants the blur at once.
void set_transition(float seconds) {
    rmp::ui::Theme t = rmp::ui::current_theme();
    t.transition = seconds;
    rmp::ui::set_theme(t);
}

// The width of the ramp along `line`: how many of its pixels are neither the
// black nor the white either side of it.
int ramp_width(const std::vector<int> &line) {
    int n = 0;
    for (const int v : line) {
        if (v > 12 && v < 243) ++n;
    }
    return n;
}

// --- the checks ---------------------------------------------------------------

// Through the backdrop's hooks, as rmp::app::detail::frame() calls them, with
// no overlay anywhere: the frame is exactly what was drawn.
void untouched_without_an_overlay() {
    bool redirected = true;
    const Shot shot = frame([&] {
        redirected = rmp::ui::detail::backdrop_redirected();
        draw_split(true);
    });
    check(!redirected,
          "no overlay asked for a blur, so the frame was drawn straight to the screen");
    check(shot.width() > 0 && shot.height() > 0, "the frame reads back");
    if (shot.width() > 0 && shot.height() > 0) {
        check(same(colour_at(shot, 0.05f, 0.5f), BLACK) &&
                  same(colour_at(shot, 0.45f, 0.5f), BLACK),
              "the left half is black, to its edge");
        check(same(colour_at(shot, 0.55f, 0.5f), WHITE) &&
                  same(colour_at(shot, 0.95f, 0.5f), WHITE),
              "the right half is white, from its edge");
    }
}

// Two scroll areas, one inside the other: what is drawn inside the
// inner one is clipped to both, and what follows it in the outer one is still
// clipped to the outer one. raylib has ONE scissor: the inner area used to
// replace the outer clip, and its end switched clipping off for the rest.
void nested_scrolls_clip_to_both() {
    const auto draw = [] {
        ClearBackground(BLACK);
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT, .padding = 0 });
        rmp::ui::scroll({ .horizontal = true,
                          .gap = 0,
                          .grow_x = false,
                          .width = 200,
                          .grow_y = false,
                          .height = 100,
                          .id = "outer" },
                        [] {
                            rmp::ui::scroll({ .horizontal = true,
                                              .gap = 0,
                                              .grow_x = false,
                                              .width = 300,
                                              .grow_y = false,
                                              .height = 300,
                                              .id = "inner" },
                                            [] {
                                                rmp::ui::panel({ .box = { .width = 400,
                                                                          .height = 400 },
                                                                 .background = RED },
                                                               [] {});
                                            });
                            // Below the inner area, wholly past the outer one.
                            rmp::ui::panel({ .box = { .width = 400, .height = 400 },
                                             .background = GREEN },
                                           [] {});
                        });
        rmp::ui::end();
    };
    frame(draw); // the areas' sizes are known from the second frame on
    frame(draw);
    const Shot shot = frame(draw);
    // A point of the design, in the picture's pixels.
    const float s = rmp::ui::scale();
    const auto at = [&](float x, float y) {
        return shot.at(static_cast<int>(x * s), static_cast<int>(y * s));
    };
    check(same(at(50, 25), RED), "inside both areas, the inner one's content shows");
    check(same(at(250, 75), BLACK) && same(at(100, 150), BLACK),
          "inside the inner area and past the outer one, beside it or below: clipped");
    check(same(at(100, 320), BLACK),
          "after the inner area's end, what follows in the outer one is still clipped");
    rmp::ui::shutdown();
}

// blur 0 is a rectangle of the veil at dim's alpha over the frame, and not a
// pixel more: the same picture as drawing that rectangle by hand.
void blur_zero_is_the_veil() {
    const Shot by_hand = split_under_rectangle(115); // 0.45 x 255, rounded
    // Frame after frame of it: whether each one was drawn into the backdrop
    // is asked while it is drawn, finish_backdrop() having put every frame
    // back on screen by the time frame() returns.
    bool redirected = false;
    bool blurred = false;
    bool all_veil = true;
    for (int i = 0; i < 3; ++i) {
        const Shot veiled = frame([&] {
            redirected = redirected || rmp::ui::detail::backdrop_redirected();
            draw_split(true);
            rmp::ui::overlay({ .blur = 0, .dim = 0.45f }, [] {});
        });
        blurred = blurred || rmp::ui::detail::backdrop_blurred();
        all_veil = identical(veiled, by_hand, "blur0_veil") && all_veil;
    }
    check(!redirected && !blurred,
          "blur 0, frame after frame: nothing redirected, nothing blurred");
    check(all_veil,
          "blur 0, dim 0.45: exactly the split under a rectangle of black at alpha 115");
}

// dim is how far towards the veil: half way turns white into half white.
void dim_half_is_half() {
    const Shot shot = split_under({ .blur = 0, .dim = 0.5f }, true);
    const Color white_side = colour_at(shot, 0.75f, 0.5f);
    const Color black_side = colour_at(shot, 0.25f, 0.5f);
    std::printf("      white under dim 0.5 = %d\n", white_side.r);
    if (!check(white_side.r >= 125 && white_side.r <= 131 && black_side.r == 0,
               "dim 0.5: white comes out 128 +/- 3, black stays black")) {
        save(shot, "dim_half", "actual");
    }
    // Out of range is the game's mistake, reported once, and made into the
    // nearest dim there is.
    const int reports = rmp::detail::report_count();
    const Shot full = split_under({ .blur = 0, .dim = 7 }, true);
    check(same(colour_at(full, 0.75f, 0.5f), BLACK) &&
              same(colour_at(full, 0.25f, 0.5f), BLACK),
          "dim 7 is dim 1: the veil all over");
    // Not a number at all is the default dim: the veil the game did not
    // change, not none.
    const Shot nan_dim =
        split_under({ .blur = 0, .dim = std::numeric_limits<float>::quiet_NaN() }, true);
    const Shot default_dim = split_under({ .blur = 0 }, true);
    check(identical(nan_dim, default_dim, "dim_nan"),
          "dim NaN is the default dim, 0.45: the same picture");
    const Shot none = split_under({ .blur = 0, .dim = -1 }, true);
    const Shot plain = frame([] { draw_split(true); });
    check(identical(none, plain, "dim_negative"), "dim -1 is dim 0: the frame untouched");
    check(rmp::detail::report_count() == reports + 1,
          "...and the three dims that are not one are one report");
}

// What a blur of 8 design units -- 4 pixels here, the UI's scale being its
// floor of 0.5 at 320 x 180 -- does to the edge of the split: far from it,
// nothing; across it, a smooth ramp centred where the edge was.
bool ramp_is_a_blur(const Shot &shot, bool across, std::string_view name) {
    const std::vector<int> line = shot.line(across);
    const int edge = (across ? WIDTH : HEIGHT) / 2; // first white pixel
    const int length = static_cast<int>(line.size());
    const auto level = [&line](int i) { return line.at(static_cast<size_t>(i)); };
    constexpr int SIGMA = 4;
    bool ok = true;
    // Far from the edge the picture is what it was, within 2 levels.
    for (int i = 0; i < length; ++i) {
        if (i < edge - 6 * SIGMA && level(i) > 2) ok = false;
        if (i >= edge + 6 * SIGMA && level(i) < 253) ok = false;
    }
    check(ok,
          std::string(name) +
              ": far from the edge, black is black and white white (+/-2)");
    // Across it, never darker on the way to the white side.
    bool rising = true;
    for (int i = edge - 6 * SIGMA; i < edge + 6 * SIGMA; ++i) {
        if (level(i + 1) + 1 < level(i)) rising = false;
    }
    check(rising, std::string(name) + ": the ramp only rises across the edge");
    // The two pixels either side of the edge are the middle of it...
    const int before = level(edge - 1);
    const int after = level(edge);
    std::printf("      %.*s: at the edge %d | %d, a sigma out %d | %d\n",
                static_cast<int>(name.size()), name.data(), before, after,
                level(edge - SIGMA), level(edge + SIGMA - 1));
    const bool middle = before >= 77 && before <= 178 && after >= 77 && after <= 178;
    check(middle, std::string(name) + ": the pixels either side of the edge are 30-70 %");
    // ...and it is a blur, not a step: a sigma out, it has not got there yet.
    const int out_black = level(edge - SIGMA);
    const int out_white = level(edge + SIGMA - 1);
    const bool soft =
        out_black >= 5 && out_black <= 115 && out_white >= 140 && out_white <= 250;
    check(soft,
          std::string(name) +
              ": a sigma either side, still on its way (2-45 %, 55-98 %)");
    // Symmetric about the edge: nothing moved.
    const bool centred = std::abs((before + after) - 255) <= 12;
    check(centred, std::string(name) + ": centred on the edge, not moved by a pixel");
    const bool all = ok && rising && middle && soft && centred;
    if (!all) save(shot, name, "actual");
    return all;
}

// The blur, in the dialect `source` names (nullopt: rlGetVersion()'s), both
// ways round.
void blurs_in(std::optional<rmp::ui::detail::ShaderSource> source,
              std::string_view name) {
    rmp::ui::detail::set_test_blur_shader(std::move(source));
    for (const bool across : { true, false }) {
        const std::string label = std::string(name) + (across ? " across" : " down");
        const Shot plain = frame([&] { draw_split(across); });
        // The frame it is asked for has the veil alone: nothing was redirected.
        const Shot first = split_under({ .blur = 8, .dim = 0 }, across);
        check(identical(first, plain, label + "_first"),
              label + ": the frame that first asks has no blur yet (dim 0: untouched)");
        // From the next, blurred.
        const Shot blurred = frame([&] {
            draw_split(across);
            check(rmp::ui::detail::backdrop_redirected(),
                  label + ": the frame after it is drawn into the backdrop");
            rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
            check(!rmp::ui::detail::backdrop_redirected(),
                  label + ": the overlay took it back to the screen");
        });
        check(rmp::ui::detail::backdrop_blurred(), label + ": and put it there blurred");
        ramp_is_a_blur(blurred, across, label);
        // A frame no overlay asks for again: drawn into the backdrop once
        // more, and put on screen exactly as drawn.
        // Whether a frame is drawn into the backdrop is asked while it is
        // drawn: by the time frame() returns, it is back on screen.
        bool redirected = false;
        const auto plain_frame = [&] {
            return frame([&] {
                redirected = rmp::ui::detail::backdrop_redirected();
                draw_split(across);
            });
        };
        const Shot after = plain_frame();
        check(redirected && identical(after, plain, label + "_untaken"),
              label + ": a redirected frame no overlay took is the frame, exactly");
        plain_frame();
        check(!redirected, label + ": and then nothing is redirected");
    }
}

// A redirected frame no overlay took goes on screen as it was drawn, the
// pixels drawn see-through included: a copy that blended them over the screen
// would show what the screen held before through them.
void untaken_translucent() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    auto draw = [] {
        draw_split(true);
        DrawRectangle(WIDTH / 4, HEIGHT / 4, WIDTH / 2, HEIGHT / 2,
                      Color{ 255, 0, 0, 128 });
    };
    const Shot plain = frame(draw);
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    bool redirected = false;
    const Shot after = frame([&] {
        redirected = rmp::ui::detail::backdrop_redirected();
        draw();
    });
    check(redirected && identical(after, plain, "untaken_translucent"),
          "a redirected frame no overlay took: its see-through pixels exactly as drawn");
    frame(draw);
}

// rmp::ui::shutdown() in the middle of a redirected frame lets the texture go
// with the rest of the UI: what was drawn into it so far goes on screen
// first, and what is drawn after it goes straight there.
void shut_down_mid_frame() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    const Shot plain = frame([] { draw_split(true); });
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    bool redirected = false;
    const Shot shot = frame([&] {
        ClearBackground(BLACK);
        redirected = rmp::ui::detail::backdrop_redirected();
        rmp::ui::shutdown();
        DrawRectangle(WIDTH / 2, 0, WIDTH - WIDTH / 2, HEIGHT, WHITE);
    });
    check(
        redirected && identical(shot, plain, "shutdown_mid_frame"),
        "rmp::ui::shutdown() in a redirected frame: the frame is all there, both halves");
    frame([] { draw_split(true); });
}

// The game's blend factors are the game's: raylib keeps one set, which
// BLEND_CUSTOM draws with, and a frame the backdrop drew leaves it as it was.
void leaves_the_blend_factors() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    // Multiply: black stays black, white turns the grey drawn over it.
    rlSetBlendFactors(RL_DST_COLOR, RL_ZERO, RL_FUNC_ADD);
    const auto draw = [] {
        draw_split(true);
        BeginBlendMode(BLEND_CUSTOM);
        DrawRectangle(0, 0, WIDTH, HEIGHT, Color{ 128, 128, 128, 255 });
        EndBlendMode();
    };
    const Shot before = frame(draw);
    check(colour_at(before, 0.25f, 0.5f).r == 0 &&
              colour_at(before, 0.75f, 0.5f).r == 128,
          "the game's BLEND_CUSTOM multiplies (the check below means something)");
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    split_under({ .blur = 8, .dim = 0 }, true); // blurred
    const bool blurred = rmp::ui::detail::backdrop_blurred();
    const Shot after = frame(draw); // redirected, and taken by no overlay
    const Shot settled = frame(draw);
    check(blurred && identical(after, before, "blend_factors_redirected") &&
              identical(settled, before, "blend_factors_after"),
          "after a blurred frame the game's BLEND_CUSTOM still multiplies");
    rlSetBlendFactors(RL_SRC_ALPHA, RL_ONE_MINUS_SRC_ALPHA, RL_FUNC_ADD);
}

// One-pixel white lines on black, `every` pixels apart from `phase`: upright
// for a blur across, lying for one down.
void draw_lines(int every, int phase, bool across) {
    ClearBackground(BLACK);
    const int length = across ? WIDTH : HEIGHT;
    for (int at = phase; at < length; at += every) {
        if (across) {
            DrawRectangle(at, 0, 1, HEIGHT, WHITE);
        } else {
            DrawRectangle(0, at, WIDTH, 1, WHITE);
        }
    }
}

// A blur loses nothing: lines one pixel wide come out as their average grey,
// wherever they fall. The small pictures the blur is drawn at must be made
// from every pixel of the frame -- read sparsely, a line on one pixel
// vanished and the same line one pixel over came out twice as bright -- and
// their taps must be one texel apart: spread further, a wide blur over lines
// 16 pixels apart came out in stripes from 2 to 35 where it is 16 all over.
struct LinesUnder {
    float blur; // design units: half that in pixels, the scale being 0.5
    int every;
    int phase_step;
};
constexpr std::array<LinesUnder, 6> LINES_UNDER{
    LinesUnder{ 4, 2, 1 }, // 2 px: drawn at half the resolution
    LinesUnder{ 8, 4, 1 }, // 4 px: at a quarter
    LinesUnder{ 24, 16, 5 }, // 12 px and up: smaller still
    LinesUnder{ 40, 16, 5 }, LinesUnder{ 80, 16, 5 }, LinesUnder{ 160, 16, 5 },
};

void keeps_every_pixel() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    for (const LinesUnder &u : LINES_UNDER) {
        const float blur = u.blur;
        const int every = u.every;
        const int expected = 255 / every;
        for (const bool across : { true, false }) {
            for (int phase = 0; phase < every; phase += u.phase_step) {
                const std::string name = "lines_" +
                    std::to_string(static_cast<int>(blur)) + "_" + std::to_string(every) +
                    "_" + std::to_string(phase) + (across ? "_across" : "_down");
                const auto draw = [&] {
                    draw_lines(every, phase, across);
                    rmp::ui::overlay({ .blur = blur, .dim = 0 }, [] {});
                };
                frame(draw); // asks
                const Shot shot = frame(draw);
                int low = 255;
                int high = 0;
                for (int y = HEIGHT / 4; y < 3 * HEIGHT / 4; ++y) {
                    for (int x = WIDTH / 4; x < 3 * WIDTH / 4; ++x) {
                        const int v = shot.at(x, y).r;
                        low = v < low ? v : low;
                        high = v > high ? v : high;
                    }
                }
                std::printf("      %s: %d..%d, the lines' average %d\n", name.c_str(),
                            low, high, expected);
                const int tolerance = every > 4 ? 4 : 10;
                const bool kept = rmp::ui::detail::backdrop_blurred() &&
                    low >= expected - tolerance && high <= expected + tolerance;
                if (!check(kept, name + ": the lines come out as their average grey")) {
                    save(shot, name, "actual");
                }
            }
        }
    }
    // Wider than the screen: the frame halved down to one texel, and that
    // one colour all over.
    const auto widest = [] {
        draw_split(true);
        rmp::ui::overlay({ .blur = 1.0e6f, .dim = 0 }, [] {});
    };
    frame(widest); // asks
    const Shot flat = frame(widest);
    const Color corner = flat.at(0, 0);
    bool one_colour = rmp::ui::detail::backdrop_blurred();
    for (int y = 0; y < HEIGHT; y += 7) {
        for (int x = 0; x < WIDTH; x += 7) {
            if (std::abs(flat.at(x, y).r - corner.r) > 1) one_colour = false;
        }
    }
    std::printf("      a blur wider than the screen: %d all over\n", corner.r);
    if (!check(one_colour && corner.r > 32 && corner.r < 223,
               "a blur wider than the screen: one grey all over")) {
        save(flat, "widest", "actual");
    }
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });
}

// The blur is in design units, as every size of the interface is: the same
// blur at twice the scale is twice as wide on screen.
void scales_with_the_interface() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    const auto width_at = [](float scale) {
        rmp::ui::set_scale(scale);
        split_under({ .blur = 8, .dim = 0 }, true); // asks
        const Shot shot = split_under({ .blur = 8, .dim = 0 }, true);
        return ramp_width(shot.line(true));
    };
    const int half = width_at(0.5f);
    const int whole = width_at(1.0f);
    rmp::ui::set_scale(0);
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });
    std::printf("      blur 8: a ramp %d pixels wide at scale 0.5, %d at 1\n", half,
                whole);
    check(half > 0 && 2 * whole >= 3 * half && whole <= 3 * half,
          "the blur is in design units: twice the scale, about twice as wide");
}

// dim and blur together: the blur under the veil.
void blur_under_a_veil() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    split_under({ .blur = 8, .dim = 0.5f }, true);
    const Shot shot = split_under({ .blur = 8, .dim = 0.5f }, true);
    const Color far_white = colour_at(shot, 0.95f, 0.5f);
    const Color edge = shot.at(WIDTH / 2, HEIGHT / 2);
    if (!check(far_white.r >= 125 && far_white.r <= 131 && edge.r > 30 && edge.r < 100,
               "blur 8 under dim 0.5: far white is half white, the edge half of that")) {
        save(shot, "blur_dim", "actual");
    }
    frame([] { draw_split(true); });
}

// The blur eases in over the theme's transition: narrow the first blurred
// frame, all of it a transition later -- and then exactly the blur asked for.
void eases_in() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    const Shot full = [&] {
        split_under({ .blur = 8, .dim = 0 }, true);
        return split_under({ .blur = 8, .dim = 0 }, true);
    }();
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });

    set_transition(0.12f);
    rmp::app::detail::set_fixed_delta(1.0f / 60.0f);
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    const Shot first = split_under({ .blur = 8, .dim = 0 }, true);
    std::array<int, 12> widths{};
    widths[0] = ramp_width(first.line(true));
    for (size_t i = 1; i < widths.size(); ++i) {
        const Shot later = split_under({ .blur = 8, .dim = 0 }, true);
        widths[i] = ramp_width(later.line(true));
    }
    const Shot last = split_under({ .blur = 8, .dim = 0 }, true);
    std::printf(
        "      ramp width, frame by frame: %d %d %d %d ... %d; asked for at once: %d\n",
        widths[0], widths[1], widths[2], widths[3], widths[11],
        ramp_width(full.line(true)));
    bool growing = true;
    for (size_t i = 1; i < widths.size(); ++i) {
        if (widths[i] < widths[i - 1]) growing = false;
    }
    check(widths[0] < widths[11] && growing,
          "the blur widens frame by frame over the transition, never narrowing");
    check(identical(last, full, "eased_in"),
          "a transition later it is exactly the blur asked for at once");
    // Gone for a transition, it eases back out to none: the next overlay
    // blurs in from sharp again, as the first did.
    for (int i = 0; i < 12; ++i) frame([] { draw_split(true); });
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    const Shot again = split_under({ .blur = 8, .dim = 0 }, true);
    check(ramp_width(again.line(true)) == widths[0],
          "gone for a transition, the next overlay blurs in from sharp again");
    // Back within a transition, it carries on from where it was: wider at
    // once than a blur starting from sharp.
    for (int i = 0; i < 4; ++i) split_under({ .blur = 8, .dim = 0 }, true);
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    const Shot back = split_under({ .blur = 8, .dim = 0 }, true);
    std::printf("      back within a transition: ramp width %d\n",
                ramp_width(back.line(true)));
    check(ramp_width(back.line(true)) > widths[0],
          "back within a transition, it carries on from where it was");
    rmp::app::detail::set_fixed_delta(0);
    set_transition(0);
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });
}

// What the backdrop said in the log while a check listened: how many times it
// gave up on the blur, a machine's condition said once.
struct {
    int gave_up = 0;
} heard;

// raylib's TraceLogCallback: its format is a C string raylib hands over.
// NOLINTBEGIN(custom-rmp-raw-pointer): raylib's signature, not ours to choose
void hear(int /*level*/, const char *text, va_list args) {
    // NOLINTEND(custom-rmp-raw-pointer)
    std::array<char, 512> line{};
    std::vsnprintf(line.data(), line.size(), text, args);
    if (std::string_view(line.data()).find("cannot blur here") !=
        std::string_view::npos) {
        ++heard.gave_up;
    }
}

// A shader that does not build is a machine's condition: the veil alone, a
// line in the log -- one, however many frames ask -- and no report.
void a_shader_that_fails() {
    const int reports = rmp::detail::report_count();
    rmp::ui::detail::ShaderSource broken =
        rmp::ui::detail::blur_shader_source(rmp::ui::detail::Glsl::CORE_330);
    broken.fragment = "#version 330\nthis is not GLSL\n";
    rmp::ui::detail::set_test_blur_shader(broken);
    bool redirected = false;
    const Shot plain = frame([] { draw_split(true); });
    bool all_plain = true;
    heard.gave_up = 0;
    SetTraceLogLevel(LOG_INFO); // where the line is said
    SetTraceLogCallback(hear);
    for (int i = 0; i < 4; ++i) {
        const Shot shot = frame([&] {
            draw_split(true);
            redirected = redirected || rmp::ui::detail::backdrop_redirected();
            rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
        });
        all_plain = identical(shot, plain, "broken_shader") && all_plain;
    }
    SetTraceLogCallback(nullptr);
    SetTraceLogLevel(LOG_WARNING);
    check(!redirected && all_plain,
          "a shader that does not build: never redirected, the frame untouched (dim 0)");
    std::printf("      \"cannot blur here\" said %d times over four frames\n",
                heard.gave_up);
    check(heard.gave_up == 1,
          "...said once in the log, and not tried again every frame after it");
    check(rmp::detail::report_count() == reports,
          "...and it is not the game's mistake: nothing reported");
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    frame([] { draw_split(true); });
}

// A scene that draws through its own render texture while the frame is
// redirected has sent the rest of the frame to the screen: reported once, and
// the blur off -- the veil alone -- until the UI starts again.
void a_scene_with_its_own_texture() {
    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    const RenderTexture2D own = LoadRenderTexture(32, 32);
    const int reports = rmp::detail::report_count();
    split_under({ .blur = 8, .dim = 0 }, true); // asks
    frame([&] {
        draw_split(true);
        BeginTextureMode(own);
        ClearBackground(RED);
        EndTextureMode();
        rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
    });
    check(rmp::detail::report_count() == reports + 1 &&
              !rmp::ui::detail::backdrop_blurred(),
          "a scene's own EndTextureMode() under the blur: reported, nothing blurred");
    bool redirected = false;
    for (int i = 0; i < 3; ++i) {
        frame([&] {
            draw_split(true);
            redirected = redirected || rmp::ui::detail::backdrop_redirected();
            rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
        });
    }
    check(!redirected && rmp::detail::report_count() == reports + 1,
          "...once, and the blur is off from there on");
    // The UI again from nothing: the blur with it.
    rmp::ui::shutdown();
    split_under({ .blur = 8, .dim = 0 }, true);
    split_under({ .blur = 8, .dim = 0 }, true);
    check(rmp::ui::detail::backdrop_blurred(),
          "after rmp::ui::shutdown() it blurs again");
    // The frame after it is redirected too, and no overlay takes it: a scene
    // drawing through its own texture there is said as well -- by the
    // frame's last hook -- and the blur is off after it all the same.
    rmp::detail::reset_reports_for_tests();
    bool asked_for = false;
    frame([&] {
        asked_for = rmp::ui::detail::backdrop_redirected();
        draw_split(true);
        BeginTextureMode(own);
        ClearBackground(RED);
        EndTextureMode();
    });
    redirected = false;
    for (int i = 0; i < 3; ++i) {
        frame([&] {
            draw_split(true);
            redirected = redirected || rmp::ui::detail::backdrop_redirected();
            rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
        });
    }
    check(asked_for && rmp::detail::report_count() == 1 && !redirected,
          "...in a redirected frame no overlay took, too: reported, and the blur off");
    rmp::ui::shutdown();
    frame([] { draw_split(true); });
    UnloadRenderTexture(own);
}

// The window changes size: the backdrop follows it. A window manager may take
// a few frames to say so, and a frame drawn between the screen's size and the
// framebuffer's agreeing is not one to measure.
bool window_is(int width, int height) {
    for (int i = 0; i < 60; ++i) {
        if (GetScreenWidth() == width && GetScreenHeight() == height &&
            GetRenderWidth() == width && GetRenderHeight() == height) {
            return true;
        }
        frame([] { ClearBackground(BLACK); });
    }
    return false;
}

void follows_a_resize() {
    SetWindowSize(WIDTH * 2, HEIGHT * 2);
    if (!check(window_is(WIDTH * 2, HEIGHT * 2), "the window doubled its size")) return;
    // Black on the left, white from x = 320 of 640; the blur is 8 x the
    // scale at 640 x 360 (0.8) = 6.4 pixels.
    const auto split = [] {
        ClearBackground(BLACK);
        DrawRectangle(WIDTH, 0, WIDTH, HEIGHT * 2, WHITE);
        rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
    };
    frame(split);
    const Shot shot = frame(split);
    const bool sized = shot.width() == WIDTH * 2 && shot.height() == HEIGHT * 2;
    std::printf("      read back %d x %d, blurred: %s\n", shot.width(), shot.height(),
                rmp::ui::detail::backdrop_blurred() ? "yes" : "no");
    check(sized && rmp::ui::detail::backdrop_blurred(), "at the new size, it blurs");
    if (sized) {
        const int left = shot.at(WIDTH - 40, HEIGHT).r;
        const int before = shot.at(WIDTH - 1, HEIGHT).r;
        const int after = shot.at(WIDTH, HEIGHT).r;
        const int right = shot.at(WIDTH + 40, HEIGHT).r;
        std::printf("      at twice the size: %d .. %d | %d .. %d\n", left, before, after,
                    right);
        if (!check(left <= 2 && right >= 253 && before >= 77 && before <= 178 &&
                       after >= 77 && after <= 178,
                   "...centred on the edge at its new place, the whole window covered")) {
            save(shot, "resized", "actual");
        }
    }
    SetWindowSize(WIDTH, HEIGHT);
    check(window_is(WIDTH, HEIGHT), "and back");
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });
}

// A size no divisor goes into: the small pictures are made from the frame as
// if it were a little larger, its edge going on, and cut back to it on the way
// to the screen. Cut wrong, the picture would be squeezed or stretched, and
// the blurred edge would no longer sit where the edge was.
void follows_an_odd_size() {
    constexpr int ODD_WIDTH = 333;
    constexpr int ODD_HEIGHT = 187;
    SetWindowSize(ODD_WIDTH, ODD_HEIGHT);
    if (!check(window_is(ODD_WIDTH, ODD_HEIGHT), "the window took an odd size")) return;
    for (const bool across : { true, false }) {
        const int edge = (across ? ODD_WIDTH : ODD_HEIGHT) / 2; // the first white pixel
        const auto split = [&] {
            ClearBackground(BLACK);
            if (across) {
                DrawRectangle(edge, 0, ODD_WIDTH - edge, ODD_HEIGHT, WHITE);
            } else {
                DrawRectangle(0, edge, ODD_WIDTH, ODD_HEIGHT - edge, WHITE);
            }
            rmp::ui::overlay({ .blur = 8, .dim = 0 }, [] {});
        };
        frame(split);
        const Shot shot = frame(split);
        const int length = across ? ODD_WIDTH : ODD_HEIGHT;
        const auto level = [&](int i) {
            return across ? shot.at(i, ODD_HEIGHT / 2).r : shot.at(ODD_WIDTH / 2, i).r;
        };
        const int before = level(edge - 1);
        const int after = level(edge);
        const std::string name = std::string("odd size ") + (across ? "across" : "down");
        std::printf("      %s: %d | %d at the edge, %d and %d at the ends\n",
                    name.c_str(), before, after, level(0), level(length - 1));
        if (!check(shot.width() == ODD_WIDTH && rmp::ui::detail::backdrop_blurred() &&
                       std::abs(before + after - 255) <= 12 && level(0) <= 2 &&
                       level(length - 1) >= 253,
                   name +
                       ": blurred, centred on the edge, black and white to the ends")) {
            save(shot, across ? "odd_across" : "odd_down", "actual");
        }
    }
    SetWindowSize(WIDTH, HEIGHT);
    check(window_is(WIDTH, HEIGHT), "and back");
    frame([] { draw_split(true); });
    frame([] { draw_split(true); });
}

// The two GPU objects rmp::assets makes for the backdrop.
void what_assets_makes() {
    const rmp::RenderTexture texture = rmp::assets::detail::make_render_texture(16, 8);
    check(texture.valid() && texture.raw().id != 0 && texture.raw().texture.width == 16 &&
              texture.raw().texture.height == 8,
          "make_render_texture(16, 8): a framebuffer 16 x 8");
    // Wider than any GPU takes a texture: raylib still hands back ids, of a
    // framebuffer the driver will not complete -- one that draws nothing.
    const rmp::RenderTexture refused =
        rmp::assets::detail::make_render_texture(1 << 17, 1);
    check(!refused.valid(),
          "make_render_texture(131072, 1), past every GPU's limit: empty, not a "
          "framebuffer "
          "that draws nothing");
    const rmp::ui::detail::ShaderSource source =
        rmp::ui::detail::blur_shader_source(rmp::ui::detail::Glsl::CORE_330);
    const rmp::Shader shader =
        rmp::assets::detail::make_shader(source.vertex, source.fragment);
    check(shader.valid() && shader.raw().id != rlGetShaderIdDefault(),
          "make_shader(): the blur, built, and not raylib's default in its place");
    const rmp::Shader fragment_only =
        rmp::assets::detail::make_shader({},
                                         "#version 330\nout vec4 finalColor;\n"
                                         "void main() { finalColor = vec4(1.0); }\n");
    check(fragment_only.valid(),
          "make_shader() with no vertex source: raylib's own vertex shader");
    const rmp::Shader not_glsl =
        rmp::assets::detail::make_shader(source.vertex, "not GLSL");
    check(!not_glsl.valid(), "a fragment that does not compile: empty");
    const rmp::ui::detail::ShaderSource es =
        rmp::ui::detail::blur_shader_source(rmp::ui::detail::Glsl::ES_100);
    const rmp::Shader mixed =
        rmp::assets::detail::make_shader(es.vertex, source.fragment);
    check(!mixed.valid(),
          "two halves that do not link (ES 1.00 and 330): empty, not raylib's default");
}

// --- looks: the TTF's letters, nine-slices, shadows, outlines, skins ---------

// A texture of the framework's own: an image made here, handed to the
// resource table so it unloads itself when the last handle goes.
rmp::Texture texture_of(const ::Image &image) {
    const Texture2D t = LoadTextureFromImage(image);
    SetTextureFilter(t, TEXTURE_FILTER_POINT);
    return rmp::Texture{ rmp::detail::adopt(rmp::detail::ResourceKind::TEXTURE, t) };
}

// Where the last pass drew its first command of `type`.
Rectangle drawn(Clay_RenderCommandType type) {
    const Clay_RenderCommandArray a = rmp::ui::detail::last_pass_commands();
    for (int32_t i = 0; i < a.length; ++i) {
        const Clay_RenderCommand &c = a.internalArray[i];
        if (c.commandType == type)
            return Rectangle{ c.boundingBox.x, c.boundingBox.y, c.boundingBox.width,
                              c.boundingBox.height };
    }
    return Rectangle{};
}

// Hot reload's GPU half (tests/watch_test.cpp has the rest): a texture whose
// file is redrawn while the game runs is loaded again into its slot, and every
// handle to it -- the one the scene keeps, the one a sprite copied -- draws
// the new picture. A file that does not decode keeps the old one.
void a_texture_reloads_in_place() {
#if !RMP_PRODUCTION_BUILD
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("rmp-ui-render-reload-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);
    const std::string root = (folder / "").string();
    rmp::assets::detail::set_resources_root(root.c_str());
    const std::string file = (folder / "hero.png").string();
    const auto put = [&](int width, Color color) {
        const ::Image picture = GenImageColor(width, 4, color);
        ExportImage(picture, file.c_str());
        UnloadImage(picture);
    };
    put(4, RED);
    {
        rmp::Texture hero = rmp::assets::load_texture("hero.png");
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): a second handle
        const rmp::Texture copy = hero;
        check(hero.valid() && hero.raw().width == 4, "the first picture loads");
        rmp::assets::detail::poll_watched_now();
        check(!hero.changed(), "and is not changed before anything is saved");

        put(8, GREEN);
        rmp::assets::detail::poll_watched_now();
        check(hero.changed() && copy.changed(),
              "a redrawn file is a change, for every handle");
        check(hero.reload(), "reload() loads it");
        check(copy.raw().width == 8 && hero.raw().id == copy.raw().id,
              "into the slot: the other handle has the new picture");
        check(!hero.changed(), "and it is not changed any more");

        std::filesystem::resize_file(file, 10); // saved half
        rmp::assets::detail::poll_watched_now();
        check(hero.changed() && !hero.reload() && hero.raw().width == 8,
              "a file that does not decode leaves the picture as it was");
    }
    rmp::assets::detail::forget_watched();
    rmp::assets::detail::set_resources_root(RMP_RESOURCES_PATH);
    std::error_code error;
    std::filesystem::remove_all(folder, error);
#endif
}

// A map drawn only where the camera looks is the same picture as the whole
// map drawn: the platformer's world, under cameras moved, zoomed and turned,
// both ways, compared pixel for pixel. And the culled draw looks at a fraction
// of the tiles.
void a_culled_map_is_the_same_picture() {
    rmp::assets::detail::set_resources_root(RMP_RESOURCES_PATH
                                            "../examples/games/07_platformer/resources/");
    const rmp::Tilemap map = rmp::assets::load_map("world.ldtk");
    check(map.valid(), "the platformer's world loads");
    if (map.valid()) {
        const Rectangle b = map.bounds();
        const std::array<Camera2D, 5> cameras{ {
            { .offset = { 0, 0 }, .target = { b.x, b.y }, .rotation = 0, .zoom = 1 },
            { .offset = { 160, 90 },
              .target = { b.x + 300, b.y + 120 },
              .rotation = 0,
              .zoom = 2 },
            { .offset = { 160, 90 },
              .target = { b.x + 500, b.y + 200 },
              .rotation = 30,
              .zoom = 1.5f },
            { .offset = { 160, 90 },
              .target = { b.x + 50, b.y + 50 },
              .rotation = 0,
              .zoom = 0.25f },
            { .offset = { 0, 0 },
              .target = { b.x - 400, b.y - 400 },
              .rotation = 0,
              .zoom = 1 },
        } };
        int index = 0;
        int differ = 0;
        int fewer = 0;
        for (const Camera2D &camera : cameras) {
            const Shot whole = frame([&] {
                BeginMode2D(camera);
                map.draw();
                EndMode2D();
            });
            const int all = rmp::tilemap::detail::tiles_considered();
            const Shot culled = frame([&] {
                BeginMode2D(camera);
                map.draw(rmp::tilemap::detail::visible_area(
                    camera,
                    Rectangle{ 0, 0, static_cast<float>(WIDTH),
                               static_cast<float>(HEIGHT) }));
                EndMode2D();
            });
            const int seen = rmp::tilemap::detail::tiles_considered();
            if (seen < all) ++fewer;
            for (int y = 0; y < HEIGHT; ++y) {
                for (int x = 0; x < WIDTH; ++x) {
                    if (!same(whole.at(x, y), culled.at(x, y))) {
                        ++differ;
                        std::printf("      camera %d differs at %d,%d\n", index, x, y);
                        x = WIDTH;
                        y = HEIGHT;
                    }
                }
            }
            ++index;
        }
        check(differ == 0, "every camera: the culled map is the whole map's picture");
        check(fewer >= 4, "and all but the zoomed-out one look at fewer tiles");
    }
    rmp::assets::detail::set_resources_root(RMP_RESOURCES_PATH);
}

// The bug a .ttf had: raylib bakes ASCII alone when it is handed no list of
// letters, so n with a tilde, the accents and the inverted question mark were
// drawn as '?'. The example's DejaVu subset has them all.
void a_ttf_has_its_latin_letters() {
    rmp::assets::detail::set_resources_root(RMP_RESOURCES_PATH
                                            "../examples/assets/01_loading/resources/");
    const rmp::Font font = rmp::assets::load_font("ui.ttf", 32);
    check(font.valid(), "the example's ui.ttf loads");
    if (font.valid()) {
        const ::Font &f = font.raw();
        for (const int c : { 0xF1, 0xE1, 0xBF, 0xA1, 0xFC }) {
            const int index = GetGlyphIndex(f, c);
            check(f.glyphs != nullptr && f.recs != nullptr &&
                      f.glyphs[index].value == c && f.recs[index].width > 0,
                  "the .ttf is baked with a letter past ASCII: n with a tilde, an "
                  "accent, the "
                  "inverted marks, a diaeresis");
        }
    }
    rmp::assets::detail::set_resources_root(RMP_RESOURCES_PATH);
}

// The two fonts that are a text file, which only a window can load: a letter goes to the
// GPU. What is wrong in one is tests/fuzz/font.cpp's to find; these two are right.
void fonts_of_text_files() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
        ("rmp-fonts-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder);

    // 24 points at 100 to the inch are 33 pixels: PIXEL_SIZE says so, and was not read.
    std::ofstream(folder / "a.bdf")
        << "STARTFONT 2.1\nFONT a\nSIZE 24 100 100\nFONTBOUNDINGBOX 8 2 0 0\n"
           "STARTPROPERTIES 2\nPIXEL_SIZE 33\nFONT_ASCENT 2\nENDPROPERTIES\nCHARS 1\n"
           "STARTCHAR A\nENCODING 65\nDWIDTH 9 0\nBBX 8 2 0 0\nBITMAP\nF0\n0F\n"
           "ENDCHAR\nENDFONT\n";
    const ::Font bdf = LoadFont((folder / "a.bdf").string().c_str());
    const int a = GetGlyphIndex(bdf, 'A');
    check(bdf.baseSize == 33 && bdf.glyphs[a].advanceX == 9 && bdf.recs[a].width == 8 &&
              GetImageColor(bdf.glyphs[a].image, 0, 0).a == 255 &&
              GetImageColor(bdf.glyphs[a].image, 0, 1).a == 0,
          "a .bdf of 100 dots an inch is of the size its pixels are, and has its letter");
    UnloadFont(bdf);

    // A size no font has is as none: the one asked for. Its atlas was half a gigabyte.
    std::ofstream(folder / "big.bdf")
        << "STARTFONT 2.1\nFONT big\nSIZE 21474 75 75\nPIXEL_SIZE 1025\n"
           "FONTBOUNDINGBOX 8 2 0 0\nCHARS 1\nSTARTCHAR A\nENCODING 65\nDWIDTH 9 0\n"
           "BBX 8 2 0 0\nBITMAP\nF0\n0F\nENDCHAR\nENDFONT\n";
    const ::Font big = LoadFontEx((folder / "big.bdf").string().c_str(), 20, nullptr, 0);
    check(big.baseSize == 20 && big.texture.height <= 1024 &&
              big.glyphs[GetGlyphIndex(big, 'A')].advanceX == 9,
          "a .bdf of 21474 points is of the size it is asked for in");
    UnloadFont(big);

    // A letter in each of two pages. The second page was freed before it was drawn into
    // the atlas.
    for (const auto &[name, colour] : { std::pair{ "0.png", RED }, { "1.png", BLUE } }) {
        const ::Image page = GenImageColor(16, 16, colour);
        ExportImage(page, (folder / name).string().c_str());
        UnloadImage(page);
    }
    std::ofstream(folder / "b.fnt")
        << "info face=\"b\" size=16\n"
           "common lineHeight=16 base=12 scaleW=16 scaleH=16 pages=2 packed=0\n"
           "page id=0 file=\"0.png\"\npage id=1 file=\"1.png\"\nchars count=2\n"
           "char id=65 x=0 y=0 width=8 height=16 xoffset=0 yoffset=0 xadvance=9 page=0\n"
           "char id=66 x=4 y=2 width=8 height=14 xoffset=0 yoffset=2 xadvance=9 page=1";
    const ::Font fnt = LoadFont((folder / "b.fnt").string().c_str());
    check(fnt.glyphCount == 2 && fnt.texture.height == 32 &&
              ColorIsEqual(GetImageColor(fnt.glyphs[0].image, 7, 15), RED) &&
              ColorIsEqual(GetImageColor(fnt.glyphs[1].image, 7, 13), BLUE),
          "a .fnt of two pages has the letters of both");
    UnloadFont(fnt);
    std::error_code error;
    std::filesystem::remove_all(folder, error);
}

// A .fnt names the pictures its letters are in, and they are beside it. load_font() handed
// it to raylib's reader of a .ttf, which knows nothing of one: it never loaded, loose or in
// a release.
void a_fnt_loads_as_any_other_font() {
    namespace pack = rmp::test::pack;
    const std::filesystem::path loose = std::filesystem::temp_directory_path() /
        ("rmp-fnt-" + std::to_string(std::random_device{}()));
    const std::filesystem::path release = loose / "release";
    std::filesystem::create_directories(loose / "fonts");
    std::filesystem::create_directories(release);

    const std::string letters =
        "info face=\"c\" size=16\n"
        "common lineHeight=16 base=12 scaleW=16 scaleH=16 pages=1 packed=0\n"
        "page id=0 file=\"c.png\"\nchars count=1\n"
        "char id=241 x=2 y=1 width=9 height=14 xoffset=0 yoffset=1 xadvance=10 page=0";
    const ::Image page = GenImageColor(16, 16, GREEN);
    ExportImage(page, (loose / "fonts" / "c.png").string().c_str());
    int size = 0;
    const std::unique_ptr<unsigned char, decltype(&MemFree)> png(
        ExportImageToMemory(page, ".png", &size), &MemFree);
    const pack::Bytes picture(png.get(), png.get() + size);
    UnloadImage(page);
    std::ofstream(loose / "fonts" / "c.fnt") << letters;
    std::ofstream(loose / "alone.fnt") << letters; // and c.png is not beside it
    pack::save(release / "resources.rres",
               pack::write({ { "fonts/c.fnt", pack::bytes_of(letters) },
                             { "fonts/c.png", picture },
                             { "alone.fnt", pack::bytes_of(letters) } }));

    const auto whole = [](const rmp::Font &font) {
        if (!font.valid()) return false;
        const ::Font &f = font.raw();
        const int n = GetGlyphIndex(f, 0xF1);
        // As big as it was drawn, whatever was asked for.
        return f.baseSize == 16 && f.glyphCount == 1 && f.glyphs[n].value == 0xF1 &&
            f.recs[n].width == 9 && f.glyphs[n].advanceX == 10 &&
            ColorIsEqual(GetImageColor(f.glyphs[n].image, 8, 13), GREEN);
    };
    for (const bool packed : { false, true }) {
        const std::filesystem::path root = (packed ? release : loose) / "";
        rmp::assets::detail::set_resources_root(root.string().c_str());
        rmp::assets::init();
        check(rmp::assets::using_pack() == packed, "a release has a pack");
        const int failed = rmp::assets::failed_loads();
        check(whole(rmp::assets::load_font("fonts/c.fnt", 40)),
              packed ? "a .fnt and its page load from the pack of a release"
                     : "a .fnt and its page load from resources/");
        check(whole(rmp::assets::detail::load_font_glyphs("fonts/c.fnt", 40, {})),
              "and it is a font for rmp::ui");
        check(rmp::assets::failed_loads() == failed, "and no load failed");
        // One whose picture is not there is not raylib's own font instead.
        check(!rmp::assets::load_font("alone.fnt", 40).valid() &&
                  rmp::assets::failed_loads() == failed + 1,
              "a .fnt without its page is a failed load");
        check(!rmp::assets::load_font("fonts/no.fnt", 40).valid() &&
                  rmp::assets::failed_loads() == failed + 2,
              "and so is one that is not there");
        rmp::assets::shutdown();
    }
    rmp::assets::detail::set_resources_root(RMP_RESOURCES_PATH);
    std::error_code error;
    std::filesystem::remove_all(loose, error);
}

// A nine-slice: 24 by 24, its eight-pixel corners red, its edges green, its
// middle blue, stretched to 200 by 120 -- the corners stay eight pixels a
// side (times the scale), the edges stretch along, the middle both ways.
void a_nine_slice_keeps_its_corners() {
    ::Image img = GenImageColor(24, 24, BLUE);
    ImageDrawRectangle(&img, 8, 0, 8, 24, GREEN);
    ImageDrawRectangle(&img, 0, 8, 24, 8, GREEN);
    ImageDrawRectangle(&img, 8, 8, 8, 8, BLUE);
    for (const int x : { 0, 16 })
        for (const int y : { 0, 16 }) ImageDrawRectangle(&img, x, y, 8, 8, RED);
    const rmp::Texture art = texture_of(img);
    UnloadImage(img);
    const rmp::ui::NineSlice frame_slice{
        .texture = art, .left = 8, .top = 8, .right = 8, .bottom = 8, .scale = 1
    };
    const auto draw = [&] {
        ClearBackground(BLACK);
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT, .padding = 0 });
        rmp::ui::image(frame_slice, { .width = 200, .height = 120 });
        rmp::ui::end();
    };
    frame(draw);
    const Shot shot = frame(draw);
    const Rectangle r = drawn(CLAY_RENDER_COMMAND_TYPE_IMAGE);
    const float corner = 8 * rmp::ui::scale();
    const auto at = [&](float x, float y) {
        return shot.at(static_cast<int>(r.x + x), static_cast<int>(r.y + y));
    };
    check(r.width > 2 * corner, "the nine-slice is wider than its two corners");
    check(same(at(corner * 0.5f, corner * 0.5f), RED) &&
              same(at(r.width - corner * 0.5f, r.height - corner * 0.5f), RED),
          "its corners are the source's corners");
    check(same(at(r.width * 0.5f, corner * 0.5f), GREEN) &&
              same(at(corner * 0.5f, r.height * 0.5f), GREEN),
          "its edges are the source's edges, stretched along");
    check(same(at(corner + 2, corner * 0.5f), GREEN),
          "and a corner ends where the source's does: eight pixels, times the scale");
    check(same(at(r.width * 0.5f, r.height * 0.5f), BLUE),
          "its middle is the source's middle");
    rmp::ui::shutdown();
}

// A shadow falls where it is told, under the box, and nowhere else.
void a_shadow_falls_under_its_box() {
    rmp::ui::Panel card{ .box = { .width = 120, .height = 60 },
                         .style = { .background = RED,
                                    .shadow = rmp::ui::Shadow{ .offset = { 0, 20 },
                                                               .blur = 0,
                                                               .color = BLACK } } };
    const auto draw = [&] {
        ClearBackground(WHITE);
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT, .padding = 10 });
        card.show([] {});
        rmp::ui::end();
    };
    frame(draw);
    const Shot shot = frame(draw);
    const Rectangle r = drawn(CLAY_RENDER_COMMAND_TYPE_RECTANGLE);
    const float below = 10 * rmp::ui::scale();
    const Color under = shot.at(static_cast<int>(r.x + r.width * 0.5f),
                                static_cast<int>(r.y + r.height + below));
    const Color inside = shot.at(static_cast<int>(r.x + r.width * 0.5f),
                                 static_cast<int>(r.y + r.height * 0.5f));
    const Color away = shot.at(shot.width() - 2, shot.height() - 2);
    check(same(under, BLACK), "below the box, the shadow");
    check(same(inside, RED), "the box is drawn over its shadow");
    check(same(away, WHITE), "and nowhere else");
    rmp::ui::shutdown();
}

// An outline around a letter: copies of it in another colour, around it.
void an_outline_goes_around_the_letters() {
    const auto white_in = [](const Shot &shot, Rectangle r) {
        int n = 0;
        for (int y = static_cast<int>(r.y); y < static_cast<int>(r.y + r.height); ++y)
            for (int x = static_cast<int>(r.x); x < static_cast<int>(r.x + r.width); ++x)
                n += same(shot.at(x, y), WHITE) ? 1 : 0;
        return n;
    };
    int plain = 0;
    int outlined = 0;
    for (const bool with : { false, true }) {
        rmp::ui::Label title{ .text = "OHO", .size = 40, .style = { .text = BLACK } };
        if (with)
            title.style.text_outline = rmp::ui::TextOutline{ .width = 2, .color = WHITE };
        const auto draw = [&] {
            ClearBackground(BLACK);
            rmp::ui::begin();
            title.show();
            rmp::ui::end();
        };
        frame(draw);
        const Shot shot = frame(draw);
        const Rectangle r = drawn(CLAY_RENDER_COMMAND_TYPE_TEXT);
        (with ? outlined : plain) = white_in(shot, r);
        rmp::ui::shutdown();
    }
    check(plain == 0, "black text on black: nothing white");
    check(outlined > 20, "with a white outline, white around every letter");
}

// Rich text, drawn a letter at a time (src/rmp/ui/rich.cpp's draw_rich): its
// colours, a typewriter's count, bold, and the letters that move.
// A bubble's tail and a portrait's motion, on a GPU: the tail is a triangle of
// the bubble's colour under it, wide at the top and a point at the bottom;
// a moved box draws nothing of its own and carries what is in it.
void tails_and_moved_boxes() {
    const Color teal{ 0, 160, 160, 255 };
    const auto tail_box = [] {
        const Clay_RenderCommandArray a = rmp::ui::detail::last_pass_commands();
        for (int32_t i = 0; i < a.length; ++i) {
            const Clay_RenderCommand &c = a.internalArray[i];
            if (rmp::ui::detail::tail_record(c))
                return Rectangle{ c.boundingBox.x, c.boundingBox.y, c.boundingBox.width,
                                  c.boundingBox.height };
        }
        return Rectangle{};
    };
    const auto draw_tail = [&] {
        ClearBackground(BLACK);
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
        rmp::ui::detail::open_tail(40, 20, teal);
        rmp::ui::end();
    };
    frame(draw_tail);
    const Shot shot = frame(draw_tail);
    const Rectangle t = tail_box();
    const int top = static_cast<int>(t.y + 1);
    const int bottom = static_cast<int>(t.y + t.height - 2);
    const int mid = static_cast<int>(t.x + t.width / 2);
    check(t.width > 0 && same(shot.at(mid, top), teal) &&
              same(shot.at(mid, bottom), teal),
          "a tail: its colour down the middle");
    check(same(shot.at(static_cast<int>(t.x + 1), bottom), BLACK) &&
              same(shot.at(static_cast<int>(t.x + t.width - 2), bottom), BLACK),
          "a tail: a point at the bottom, nothing at its lower corners");
    rmp::ui::shutdown();

    // The carrier draws nothing: a moved box with nothing in it is black.
    const auto empty = [&] {
        ClearBackground(BLACK);
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
        rmp::ui::detail::open_moved({ 0, 0 }, 1, 1);
        rmp::ui::column({ .width = 100, .height = 100 }, [] {});
        rmp::ui::detail::close_moved();
        rmp::ui::end();
    };
    frame(empty);
    const Shot blank = frame(empty);
    bool any = false;
    for (int y = 0; y < GetScreenHeight() && !any; ++y)
        for (int x = 0; x < GetScreenWidth() && !any; ++x)
            any = !same(blank.at(x, y), BLACK);
    rmp::ui::shutdown();
    check(!any, "a moved box draws nothing of its own");

    // What is in it moves with it.
    const auto box_at = [&](Vector2 offset) {
        const auto draw = [&] {
            ClearBackground(BLACK);
            rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
            rmp::ui::detail::open_moved(offset, 1, 1);
            rmp::ui::panel(
                { .box = { .width = 60, .height = 60 }, .background = teal, .radius = 0 },
                [] {});
            rmp::ui::detail::close_moved();
            rmp::ui::end();
        };
        frame(draw);
        const Shot s = frame(draw);
        // The panel's row: the rectangle that is not the carrier.
        int y = 0;
        const Clay_RenderCommandArray a = rmp::ui::detail::last_pass_commands();
        for (int32_t i = 0; i < a.length; ++i) {
            const Clay_RenderCommand &c = a.internalArray[i];
            const auto r = rmp::ui::detail::draw_record(c);
            if (c.commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE && !(r && r->carrier))
                y = static_cast<int>(c.boundingBox.y + c.boundingBox.height / 2);
        }
        int first = -1;
        for (int x = 0; x < GetScreenWidth() && first < 0; ++x) {
            if (same(s.at(x, y), teal)) first = x;
        }
        rmp::ui::shutdown();
        return first;
    };
    const int still = box_at({ 0, 0 });
    const int moved = box_at({ 25, 0 });
    check(still >= 0 &&
              std::abs(static_cast<float>(moved - still) - rmp::ui::detail::px(25)) <= 1,
          "a moved box carries what is in it, by its offset");
}

void rich_text_draws_its_letters() {
    // What a rich text puts in its box: the pixels that match, and the ones
    // that are not the black under it.
    struct Count {
        int matching = 0;
        int lit = 0;
        int coloured = 0; // neither grey nor black: a hue
    };
    const auto count = [](const Shot &shot, Rectangle r, Color want) {
        Count n;
        for (int y = static_cast<int>(r.y); y < static_cast<int>(r.y + r.height); ++y) {
            for (int x = static_cast<int>(r.x); x < static_cast<int>(r.x + r.width);
                 ++x) {
                const Color c = shot.at(x, y);
                n.matching += same(c, want) ? 1 : 0;
                n.lit += same(c, BLACK) ? 0 : 1;
                const int hi = std::max({ c.r, c.g, c.b });
                const int lo = std::min({ c.r, c.g, c.b });
                n.coloured += hi - lo > 60 ? 1 : 0;
            }
        }
        return n;
    };
    const auto shoot = [&](std::string_view markup, rmp::ui::RichTextOptions o,
                           Color want) {
        o.id = "rich";
        const auto draw = [&] {
            ClearBackground(BLACK);
            rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
            rmp::ui::rich_text(rmp::Text(std::string(markup)), o);
            rmp::ui::end();
        };
        frame(draw);
        const Shot shot = frame(draw);
        const Count n = count(shot, drawn(CLAY_RENDER_COMMAND_TYPE_CUSTOM), want);
        rmp::ui::shutdown();
        return n;
    };
    const rmp::ui::RichTextOptions wide{ .width = 400, .size = 40.0f };
    const Color pure_red{ 255, 0, 0, 255 };
    check(shoot("[color=#ff0000]MMMM[/color]", wide, pure_red).matching > 40,
          "rich text: [color] paints its letters");
    check(shoot("[color=#ff0000]MMMM[/color]",
                { .width = 400, .size = 40.0f, .visible = 0 }, RED)
                  .lit == 0,
          "rich text: a typewriter at 0 letters draws none");
    const int plain = shoot("MMMM", wide, WHITE).lit;
    const int bold = shoot("[b]MMMM[/b]", wide, WHITE).lit;
    check(plain > 0 && bold > plain, "rich text: [b] is wider strokes than plain");
    check(shoot("[rainbow]MMMM[/rainbow]", wide, WHITE).coloured > 40,
          "rich text: [rainbow] colours its letters");
    // Wave and shake move with the rich text's clock: ten frames of 1/60 s
    // apart, the same letters stand elsewhere.
    const auto differ = [](const Shot &a, const Shot &b) {
        int n = 0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x) n += same(a.at(x, y), b.at(x, y)) ? 0 : 1;
        return n;
    };
    rmp::app::detail::set_fixed_delta(1.0f / 60); // frame() steps the clock
    for (const std::string_view moving :
         { "[wave]MMMMMMMM[/wave]", "[shake]MMMMMMMM[/shake]" }) {
        const auto draw = [&] {
            ClearBackground(BLACK);
            rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
            rmp::ui::rich_text(rmp::Text(std::string(moving)),
                               { .width = 600, .size = 40.0f, .id = "rich" });
            rmp::ui::end();
        };
        frame(draw);
        const Shot first = frame(draw);
        for (int i = 0; i < 9; ++i) frame(draw);
        const Shot later = frame(draw);
        check(differ(first, later) > 0,
              "rich text: " + std::string(moving) + " moves its letters");
        rmp::ui::shutdown();
    }
    rmp::app::detail::set_fixed_delta(0);
}

// A skin is the box: its picture, not the theme's fill.
void a_skin_is_the_box() {
    const ::Image img = GenImageColor(8, 8, GREEN);
    const rmp::Texture art = texture_of(img);
    UnloadImage(img);
    rmp::ui::Button play{ .text = "Play",
                          .style = { .skin = rmp::ui::Skin{ .normal = art } } };
    const auto draw = [&] {
        ClearBackground(BLACK);
        rmp::ui::begin();
        play.show();
        rmp::ui::end();
    };
    frame(draw);
    const Shot shot = frame(draw);
    const Rectangle r = drawn(CLAY_RENDER_COMMAND_TYPE_IMAGE);
    check(r.width > 0, "the skinned button draws its picture");
    check(same(shot.at(static_cast<int>(r.x + 2), static_cast<int>(r.y + 2)), GREEN),
          "and its box is the picture, not the theme's surface");
    rmp::ui::shutdown();
}

// The framework's own look, on a GPU: the dark theme's panel fades in, and
// once it has arrived it sits on a soft shadow, darker below it than beside it.
void the_framework_look() {
    // A copy: set_theme() below writes over what current_theme() refers to.
    // NOLINTNEXTLINE(performance-unnecessary-copy-initialization)
    const rmp::ui::Theme before = rmp::ui::current_theme();
    rmp::ui::Theme t = rmp::ui::theme_dark();
    t.transition = 0;
    rmp::ui::set_theme(t);
    const Color page = Color{ 200, 200, 200, 255 };
    const auto draw = [&] {
        ClearBackground(page);
        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT, .padding = 20 });
        rmp::ui::panel({ .box = { .width = 160, .height = 80 } }, [] {});
        rmp::ui::end();
    };
    frame(draw);
    const Shot first = frame(draw);
    const Rectangle r = drawn(CLAY_RENDER_COMMAND_TYPE_RECTANGLE);
    const int cx = static_cast<int>(r.x + r.width * 0.5f);
    const int cy = static_cast<int>(r.y + r.height * 0.5f);
    const Color arriving = first.at(cx, cy);
    // Its 0.18 s go by on raylib's clock here: half a second of frames.
    const double start = GetTime();
    while (GetTime() - start < 0.5) frame(draw);
    const Shot arrived = frame(draw);
    const Color inside = arrived.at(cx, cy);
    check(!same(arriving, inside), "the panel is still arriving on its second frame");
    check(same(inside, t.panel), "and then it is the theme's panel colour");
    const Color below =
        arrived.at(cx, static_cast<int>(r.y + r.height + 6 * rmp::ui::scale()));
    check(below.r < page.r && below.g < page.g && below.b < page.b,
          "with a shadow under it, darker than the page");
    check(same(arrived.at(arrived.width() - 2, arrived.height() - 2), page),
          "and the page untouched away from it");
    rmp::ui::set_theme(before);
    rmp::ui::shutdown();
}

// raylib's batch holds RL_DEFAULT_BATCH_BUFFER_ELEMENTS quads' worth of
// vertices (8192 quads on the desktop) and draws itself when they run out --
// from inside rlVertex3f() when the primitive being written is the one that
// fills it, whose patch (thirdparty/raylib/PATCHES.md) reads the buffer and
// the counter once, after that flush. A shape function flushes on its way out
// (rlSetTexture(0)) when the batch is exactly full, so only vertices written
// in one rlBegin() reach the flush inside: triangles, three at a time, past
// the batch's end. Drawn straight through, and again with the batch drawn by
// hand every thousand, so it never fills; the begins and ends are the same in
// both, so are the triangles, their order and their depth, and the two
// pictures must be the same pixel for pixel.
void a_full_batch_draws_what_it_filled_with() {
    constexpr int TRIANGLES = 15000;
    constexpr int RUN = 1000;
    const auto picture = [](bool by_hand) {
        BeginDrawing();
        ClearBackground(BLACK);
        rlBegin(RL_TRIANGLES);
        for (int i = 0; i < TRIANGLES; ++i) {
            if (i > 0 && i % RUN == 0) {
                rlEnd();
                if (by_hand) rlDrawRenderBatchActive();
                rlBegin(RL_TRIANGLES);
            }
            const auto x = static_cast<float>((i * 37) % WIDTH);
            const auto y = static_cast<float>((i * 53) % HEIGHT);
            rlColor4ub(static_cast<unsigned char>(i * 7),
                       static_cast<unsigned char>(i * 13),
                       static_cast<unsigned char>(i * 29),
                       static_cast<unsigned char>(128 + (i % 128)));
            rlVertex2f(x, y);
            rlVertex2f(x + static_cast<float>(i % 7) - 3, y + 6);
            rlVertex2f(x + 6, y + static_cast<float>(i % 5));
        }
        rlEnd();
        Shot shot = read_back();
        EndDrawing();
        return shot;
    };
    const Shot straight = picture(false);
    const Shot flushed = picture(true);
    if (!check(straight.usable() && flushed.usable(), "both batches read back")) return;
    int differ = 0;
    int lit = 0;
    for (int y = 0; y < HEIGHT; ++y) {
        for (int x = 0; x < WIDTH; ++x) {
            if (!same(straight.at(x, y), flushed.at(x, y))) ++differ;
            if (!same(straight.at(x, y), BLACK)) ++lit;
        }
    }
    check(lit > WIDTH * HEIGHT / 4,
          "more triangles than one batch holds cover the frame");
    check(differ == 0,
          "a batch that fills mid-primitive draws what one flushed by hand does");
}

} // namespace

// rlGetRenderStats() (our patch, thirdparty/raylib/PATCHES.md), which
// `rmp run perf --verbose` prints: the draw calls rlgl made, their vertices
// and the batches it drew, and the batch's limits. Counted where OpenGL is
// called, so a test that draws knows each number before it reads it.
void rlgl_counts_what_it_draws() {
    const rlRenderStats limits = rlGetRenderStats();
    // [raylib.batch] in the framework's .toml keeps raylib's own.
    check(limits.batchQuads == 8192 && limits.batchBuffers == 1 &&
              limits.batchDrawCalls == 256,
          "the batch's limits are the ones raylib made it with");

    BeginDrawing();
    ClearBackground(BLACK);
    rlDrawRenderBatchActive();
    rlResetRenderStats();
    const rlRenderStats none = rlGetRenderStats();
    check(none.drawCalls == 0 && none.vertices == 0 && none.flushes == 0,
          "a reset counts from nothing");
    check(none.batchQuads == 8192, "...the limits kept");
    rlDrawRenderBatchActive();
    check(rlGetRenderStats().flushes == 0, "an empty batch drawn is no flush");

    for (int i = 0; i < 10; ++i) DrawRectangle(i * 4, 0, 3, 3, RED);
    rlDrawRenderBatchActive();
    const rlRenderStats ten = rlGetRenderStats();
    check(ten.drawCalls == 1 && ten.vertices == 40 && ten.flushes == 1,
          "ten rectangles: one draw call of forty vertices, one flush");

    // A change of mode is a draw call more: lines, then quads.
    rlResetRenderStats();
    DrawLine(0, 10, 20, 10, WHITE);
    DrawRectangle(0, 20, 3, 3, RED);
    rlDrawRenderBatchActive();
    const rlRenderStats two = rlGetRenderStats();
    check(two.drawCalls == 2 && two.vertices == 6 && two.flushes == 1,
          "a line and a rectangle: two draw calls, six vertices");

    // One rectangle more than the batch holds: it is drawn when full, and
    // again at the end.
    rlResetRenderStats();
    for (int i = 0; i <= limits.batchQuads; ++i) DrawRectangle(i % WIDTH, 30, 1, 1, RED);
    rlDrawRenderBatchActive();
    const rlRenderStats full = rlGetRenderStats();
    check(full.flushes == 2 && full.drawCalls == 2 &&
              std::cmp_equal(full.vertices, 4 * (limits.batchQuads + 1)),
          "a batch and one quad more: two flushes, every vertex counted once");

    // Outside the batch: a mesh draws through rlDrawVertexArrayElements(),
    // and drawn three times at once through the instanced call.
    Mesh plane = GenMeshPlane(10, 10, 1, 1); // 4 vertices, 2 triangles
    UploadMesh(&plane, false);
    const Material material = LoadMaterialDefault();
    rlResetRenderStats();
    DrawMesh(plane, material, MatrixIdentity());
    const rlRenderStats mesh = rlGetRenderStats();
    check(mesh.drawCalls == 1 && mesh.vertices == 6 && mesh.flushes == 0,
          "a mesh is one draw call of its six indices, and no flush");
    const std::array<Matrix, 3> where{ MatrixIdentity(), MatrixTranslate(1, 0, 0),
                                       MatrixTranslate(2, 0, 0) };
    rlResetRenderStats();
    DrawMeshInstanced(plane, material, where.data(), static_cast<int>(where.size()));
    const rlRenderStats instanced = rlGetRenderStats();
    check(instanced.drawCalls == 1 && instanced.vertices == 18,
          "three instances in one draw call: every instance's vertices");
    UnloadMaterial(material);
    UnloadMesh(plane);
    EndDrawing();
    rlResetRenderStats();
}

// --- [window] redraw = "changed" --------------------------------------------

// A picture's number, by drawing it: empty when rlgl cannot know it.
template <class Draw> std::optional<std::uint64_t> number_of(Draw draw, bool dry) {
    BeginDrawing();
    rlBeginPicture(dry);
    ClearBackground(BLACK);
    draw();
    rlDrawRenderBatchActive();
    // NOLINTNEXTLINE(google-runtime-int): rlEndPicture()'s
    unsigned long long number = 0;
    const bool known = rlEndPicture(&number);
    EndDrawing();
    if (!known) return std::nullopt;
    return number;
}

// rlBeginPicture() and rlEndPicture() (our patch, thirdparty/raylib/PATCHES.md).
void a_picture_has_a_number() {
    const Image four = GenImageColor(4, 4, WHITE);
    const Texture2D white = LoadTextureFromImage(four);
    UnloadImage(four);
    const Shader shader = LoadShaderFromMemory(nullptr, nullptr);
    const RenderTexture2D target = LoadRenderTexture(8, 8);
    const auto nothing = [] {};
    (void)number_of(nothing, false); // the loads above are news to one frame
    const auto box = [](Rectangle r, Color c) {
        return [r, c] { DrawRectangleRec(r, c); };
    };
    const auto plain = number_of(box({ 4, 4, 9, 9 }, RED), false);
    check(plain && plain == number_of(box({ 4, 4, 9, 9 }, RED), false),
          "the same picture has the same number");
    check(plain == number_of(box({ 4, 4, 9, 9 }, RED), true),
          "...and worked out without drawing it, too");
    std::vector<std::optional<std::uint64_t>> seen{ plain };
    const auto another = [&seen](std::optional<std::uint64_t> number,
                                 std::string_view what) {
        check(number && std::ranges::find(seen, number) == seen.end(), what);
        seen.push_back(number);
    };
    another(number_of(nothing, true), "nothing at all is another");
    another(number_of(box({ 5, 4, 9, 9 }, RED), true), "one pixel aside is another");
    another(number_of(box({ 4, 4, 9, 9 }, MAROON), true), "another colour is another");
    another(number_of([&] { DrawTexture(white, 4, 4, RED); }, true), "so is a texture");
    another(number_of(
                [&] {
                    BeginScissorMode(0, 0, 6, 6);
                    DrawRectangleRec({ 4, 4, 9, 9 }, RED);
                    EndScissorMode();
                },
                true),
            "a scissor");
    another(number_of(
                [&] {
                    BeginBlendMode(BLEND_ADDITIVE);
                    DrawRectangleRec({ 4, 4, 9, 9 }, RED);
                    EndBlendMode();
                },
                true),
            "a blend mode");
    another(number_of(
                [&] {
                    BeginMode2D(
                        { .offset = {}, .target = { 1, 0 }, .rotation = 0, .zoom = 1 });
                    DrawRectangleRec({ 4, 4, 9, 9 }, RED);
                    EndMode2D();
                },
                true),
            "a camera");
    another(number_of(
                [&] {
                    BeginDrawing();
                    ClearBackground(BLUE);
                    DrawRectangleRec({ 4, 4, 9, 9 }, RED);
                },
                true),
            "and another background");

    // What no number knows.
    const float value = 1;
    check(!number_of([&] { SetShaderValue(shader, 0, &value, SHADER_UNIFORM_FLOAT); },
                     true),
          "a uniform makes a picture unknown");
    const std::array<Color, 16> pixels{};
    UpdateTexture(white, pixels.data());
    check(!number_of(box({ 4, 4, 9, 9 }, RED), true),
          "so do a texture's new pixels, though they were given before the frame");
    check(number_of(box({ 4, 4, 9, 9 }, RED), true) == plain, "...in that frame alone");

    // A render texture is drawn, dry or not.
    check(!number_of(
              [&] {
                  BeginTextureMode(target);
                  ClearBackground(BLACK);
                  DrawRectangle(0, 0, 8, 8, GREEN);
                  EndTextureMode();
              },
              true),
          "a render texture makes it unknown too");
    const Image drawn = LoadImageFromTexture(target.texture);
    check(ColorIsEqual(GetImageColor(drawn, 3, 3), GREEN),
          "...and misses nothing of what was drawn in it");
    UnloadImage(drawn);

    // Dry is dry: no draw call, and the frame buffer as it was.
    rlResetRenderStats();
    (void)number_of(box({ 0, 0, 40, 40 }, RED), true);
    check(rlGetRenderStats().drawCalls == 0, "a dry picture is no draw call");
    UnloadRenderTexture(target);
    UnloadShader(shader);
    UnloadTexture(white);
}

struct StillMenu : rmp::Scene {
    std::string label = "Play";
    int drawn = 0;
    void _draw() override {
        ++drawn;
        rmp::ui::begin();
        rmp::ui::button(label);
        rmp::ui::end();
    }
};

// The whole frame, as the app runs it.
void a_menu_nobody_touches_is_not_drawn() {
    rmp::app::detail::set_redraw_changed(true);
    auto made = std::make_unique<StillMenu>();
    StillMenu &menu = *made;
    rmp::scenes::detail::start(std::move(made));
    const auto draw_calls = [] {
        rlResetRenderStats();
        rmp::app::detail::begin_frame();
        rmp::app::detail::frame(1.0F / 60);
        rmp::app::detail::end_frame();
        return rlGetRenderStats().drawCalls;
    };
    int busy = 0;
    while (draw_calls() > 0 && busy < 120) ++busy;
    check(busy < 120, "a menu nobody touches stops being drawn");
    int calls = 0;
    const int before = menu.drawn;
    for (int i = 0; i < 12; ++i) calls += draw_calls() > 0 ? 1 : 0;
    check(calls <= 1, "...and stays so, but for one frame in half a second");
    check(menu.drawn == before + 12, "its _draw() runs in every one of them");
    menu.label = "Continue";
    const bool at_once = draw_calls() > 0;
    check(at_once || draw_calls() > 0, "what changes is drawn a frame later at most");
    rmp::app::detail::set_redraw_changed(false);
    calls = 0;
    for (int i = 0; i < 40; ++i) calls += draw_calls() > 0 ? 1 : 0;
    check(calls == 40, "and with redraw = \"always\" every frame is");
    rmp::scenes::detail::shutdown();
}

// --- rmp::ecs: a crowd in one draw call -----------------------------------
//
// Every check draws the same sprites three ways -- one instanced draw call,
// the fallback the software renderer and ES 2.0 take (draw_one_by_one_for_
// tests()), and DrawTexturePro() or DrawRectanglePro() by hand -- and holds
// them to the same pixels. A rotated sprite takes the GPU's sine and cosine
// where raylib takes the C library's, so it may put an edge a pixel apart:
// those are held to a few edge pixels, and to the same middle.

namespace {

using rmp::ecs::SpriteInstance;

// A sheet whose every texel differs, so a sprite that samples the wrong one,
// or flips the wrong way, shows it.
rmp::Texture distinct_sheet() {
    ::Image image = GenImageColor(16, 8, BLANK);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 16; ++x) {
            ImageDrawPixel(&image, x, y,
                           Color{ static_cast<unsigned char>(x * 16),
                                  static_cast<unsigned char>(y * 32),
                                  static_cast<unsigned char>(255 - x * 8 - y * 4), 255 });
        }
    }
    rmp::Texture sheet = texture_of(image);
    UnloadImage(image);
    return sheet;
}

// DrawTexturePro() as each sprite means it: no source is the whole texture,
// no size is the source's own.
void sprites_by_hand(const Texture2D &t, std::span<const SpriteInstance> sprites) {
    for (const SpriteInstance &s : sprites) {
        Rectangle source = s.source;
        if (source.width == 0 && source.height == 0)
            source = Rectangle{ 0, 0, static_cast<float>(t.width),
                                static_cast<float>(t.height) };
        Vector2 size = s.size;
        if (size.x == 0 && size.y == 0)
            size = { std::abs(source.width), std::abs(source.height) };
        DrawTexturePro(t, source, { s.position.x, s.position.y, size.x, size.y },
                       s.origin, s.rotation, s.tint);
    }
}

void rects_by_hand(std::span<const SpriteInstance> rects) {
    for (const SpriteInstance &r : rects) {
        DrawRectanglePro({ r.position.x, r.position.y, r.size.x, r.size.y }, r.origin,
                         r.rotation, r.tint);
    }
}

// Whole, a frame, scaled, flipped either way and both, an origin, a tint, a
// translucent one over the others, a destination given negative: what
// DrawTexturePro() takes, unrotated or turned by `turn` degrees each.
std::vector<SpriteInstance> sprite_cases(float turn) {
    std::vector<SpriteInstance> out{
        { .position = { 8, 8 } },
        { .position = { 40, 8 }, .source = { 4, 2, 6, 4 } },
        { .position = { 64, 8 }, .size = { 48, 24 } },
        { .position = { 120, 8 }, .source = { 0, 0, -16, 8 } },
        { .position = { 144, 8 }, .source = { 0, 0, 16, -8 } },
        { .position = { 168, 8 }, .size = { 32, 16 }, .source = { 2, 1, -12, -6 } },
        { .position = { 230, 30 }, .size = { 40, 20 }, .origin = { 20, 10 } },
        { .position = { 8, 60 }, .size = { 64, 32 }, .tint = Color{ 255, 128, 64, 255 } },
        { .position = { 40, 70 },
          .size = { 64, 32 },
          .tint = Color{ 255, 255, 255, 128 } },
        { .position = { 140, 60 }, .size = { -32, -16 }, .source = { 8, 0, 8, 8 } },
        { .position = { 200, 100 }, .size = { 3, 2 }, .source = { 5, 5, 1, 1 } },
    };
    if (turn != 0) {
        for (std::size_t i = 0; i < out.size(); ++i) {
            out[i].rotation = turn * static_cast<float>(i + 1);
            out[i].origin = Vector2{ 6, 3 };
        }
    }
    return out;
}

std::vector<SpriteInstance> rect_cases(float turn) {
    std::vector<SpriteInstance> out{
        { .position = { 10, 10 }, .size = { 30, 20 }, .tint = RED },
        { .position = { 50, 10 }, .size = { 1, 1 }, .tint = GREEN },
        { .position = { 70, 20 },
          .size = { 40, 40 },
          .origin = { 20, 20 },
          .tint = BLUE },
        { .position = { 20, 25 }, .size = { 60, 30 }, .tint = Color{ 255, 255, 0, 100 } },
        { .position = { 150.5f, 90.5f }, .size = { 17.25f, 9.75f }, .tint = ORANGE },
    };
    if (turn != 0) {
        for (std::size_t i = 0; i < out.size(); ++i)
            out[i].rotation = turn * static_cast<float>(i + 1);
    }
    return out;
}

template <class Draw> Shot ecs_picture(Draw &&draw) {
    BeginDrawing();
    ClearBackground(DARKGRAY);
    draw();
    Shot shot = read_back();
    EndDrawing();
    return shot;
}

// How many pixels differ, and how many are not the background.
struct Difference {
    int differ = 0;
    int lit = 0;
};

Difference difference(const Shot &a, const Shot &b) {
    Difference d;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            if (!same(a.at(x, y), b.at(x, y))) ++d.differ;
            if (!same(a.at(x, y), DARKGRAY)) ++d.lit;
        }
    }
    return d;
}

// Drawn three ways inside `around` (a camera, a pushed matrix, or nothing),
// and every pair held to the same pixels -- or, `edges`, to few pixels apart.
template <class Around>
void three_ways(std::string_view name, const Texture2D &sheet,
                const std::vector<SpriteInstance> &sprites, bool rects, bool edges,
                Around &&around) {
    rmp::ecs::SpriteBatch batch;
    for (const SpriteInstance &s : sprites) batch.add(s);
    const auto instanced =
        ecs_picture([&] { around([&] { rects ? batch.draw() : batch.draw(sheet); }); });
    rmp::ecs::detail::draw_one_by_one_for_tests(true);
    const auto one_by_one = ecs_picture([&] {
        around([&] {
            rects ? rmp::ecs::draw_rects(sprites)
                  : rmp::ecs::draw_sprites(sheet, sprites);
        });
    });
    rmp::ecs::detail::draw_one_by_one_for_tests(false);
    const auto by_hand = ecs_picture([&] {
        around([&] { rects ? rects_by_hand(sprites) : sprites_by_hand(sheet, sprites); });
    });
    if (!check(instanced.usable() && one_by_one.usable() && by_hand.usable(),
               std::string(name) + ": the three pictures read back"))
        return;
    check(difference(by_hand, ecs_picture([] {})).differ > 100,
          std::string(name) + ": raylib's picture has something in it");
    check(identical(one_by_one, by_hand, std::string(name) + "-one-by-one"),
          std::string(name) + ": one by one is DrawTexturePro's pixels");
    if (!edges) {
        check(identical(instanced, by_hand, std::string(name) + "-instanced"),
              std::string(name) + ": one instanced draw call is the same pixels");
        return;
    }
    // Turned: the same sprites, an edge apart at most. A wrong origin, a
    // wrong sign or the wrong corner moves whole sprites, far past this.
    const Difference d = difference(instanced, by_hand);
    std::printf("      %d of %d lit pixels differ\n", d.differ, d.lit);
    if (d.differ * 40 > d.lit) save(instanced, name, "instanced");
    check(d.lit > 500 && d.differ * 40 <= d.lit,
          std::string(name) + ": instanced, within an edge pixel of raylib's");
}

void instanced_sprites_are_raylibs() {
    const auto no_around = [](const auto &draw) { draw(); };
    const rmp::Texture sheet = distinct_sheet();
    const Texture2D &t = sheet;
    three_ways("ecs sprites", t, sprite_cases(0), false, false, no_around);
    three_ways("ecs rects", t, rect_cases(0), true, false, no_around);

    // Inside a scene's camera: offset, target, zoom and a turn of its own.
    Camera2D camera{};
    camera.offset = { 30, 12 };
    camera.target = { 6, 4 };
    camera.zoom = 1.5f;
    const auto in_camera = [&camera](const auto &draw) {
        BeginMode2D(camera);
        draw();
        EndMode2D();
    };
    three_ways("ecs sprites in a camera", t, sprite_cases(0), false, false, in_camera);
    camera.rotation = 30;
    three_ways("ecs sprites in a turned camera", t, sprite_cases(0), false, false,
               in_camera);
    // Inside rlPushMatrix(): raylib moves each vertex on the CPU, the batch
    // hands the GPU the matrix -- the same place, rounded another way. A
    // scale that puts a pixel's centre exactly on a texel's edge (1.5: every
    // third pixel) may take the texel beside it there (seen: lines of 686
    // pixels a texel apart, the geometry the same), so the scale is one that
    // never does.
    const auto pushed = [](const auto &draw) {
        rlPushMatrix();
        rlTranslatef(7, -3, 0);
        rlScalef(1, 2, 1);
        draw();
        rlPopMatrix();
    };
    three_ways("ecs sprites in a pushed matrix", t, sprite_cases(0), false, false,
               pushed);
    three_ways("ecs rects in a pushed matrix", t, rect_cases(0), true, false, pushed);

    three_ways("ecs sprites turned", t, sprite_cases(17), false, true, no_around);
    three_ways("ecs rects turned", t, rect_cases(23), true, true, no_around);
}

// What a frame is made of: raylib's batch, then the crowd, then raylib again
// -- on top of each other in that order, as one by one.
void instanced_sprites_keep_the_order() {
    const rmp::Texture sheet = distinct_sheet();
    const Texture2D &t = sheet;
    const std::vector<SpriteInstance> crowd{
        { .position = { 20, 20 }, .size = { 80, 40 } },
        { .position = { 60, 40 }, .size = { 80, 40 } }
    };
    const std::vector<SpriteInstance> second{ { .position = { 100, 30 },
                                                .size = { 50, 50 } } };
    rmp::ecs::SpriteBatch first_batch;
    rmp::ecs::SpriteBatch second_batch;
    for (const SpriteInstance &s : crowd) first_batch.add(s);
    for (const SpriteInstance &s : second) second_batch.add(s);
    const std::vector<SpriteInstance> sparks{
        { .position = { 90, 50 }, .size = { 30, 30 }, .tint = Color{ 0, 255, 255, 160 } }
    };
    const auto layered = ecs_picture([&] {
        DrawRectangle(10, 10, 60, 60, RED);
        first_batch.draw(t);
        DrawRectangle(50, 30, 40, 40, Color{ 0, 0, 255, 200 });
        second_batch.draw(t);
        rmp::ecs::draw_rects(sparks);
        DrawTexture(t, 120, 70, WHITE);
    });
    const auto by_hand = ecs_picture([&] {
        DrawRectangle(10, 10, 60, 60, RED);
        sprites_by_hand(t, crowd);
        DrawRectangle(50, 30, 40, 40, Color{ 0, 0, 255, 200 });
        sprites_by_hand(t, second);
        rects_by_hand(sparks);
        DrawTexture(t, 120, 70, WHITE);
    });
    check(identical(layered, by_hand, "ecs-order"),
          "raylib, a batch, raylib, a batch, draw_rects(), raylib: drawn in that order");
}

// A batch keeps two buffers and draws from each in turn, and makes both again
// when the crowd outgrows them (they start at 256 sprites): five frames of
// one batch, the third past that, are each the frame drawn by hand.
void a_batch_draws_frame_after_frame() {
    const rmp::Texture sheet = distinct_sheet();
    const Texture2D &t = sheet;
    rmp::ecs::SpriteBatch batch;
    for (const int count : { 3, 40, 400, 400, 5 }) {
        batch.clear();
        std::vector<SpriteInstance> crowd;
        for (int i = 0; i < count; ++i) {
            crowd.push_back({ .position = { static_cast<float>((i * 7 + count) % WIDTH),
                                            static_cast<float>(i * 5 % HEIGHT) },
                              .size = { 9, 6 } });
            batch.add(crowd.back());
        }
        const auto drawn = ecs_picture([&] { batch.draw(t); });
        const auto by_hand = ecs_picture([&] { sprites_by_hand(t, crowd); });
        const std::string name = "ecs-frames-" + std::to_string(count);
        check(identical(drawn, by_hand, name),
              name + ": one batch, frame after frame, is the same pixels");
    }
}

// The draw calls rlgl counts (rlGetRenderStats(), our patch): a crowd is one,
// whatever its size; what raylib gathered before it is drawn first.
void a_crowd_is_one_draw_call() {
    const rmp::Texture sheet = distinct_sheet();
    const Texture2D &t = sheet;
    rmp::ecs::SpriteBatch batch;
    for (int i = 0; i < 50000; ++i) {
        batch.add({ .position = { static_cast<float>(i % WIDTH),
                                  static_cast<float>((i / WIDTH) % HEIGHT) },
                    .size = { 1, 1 },
                    .source = { static_cast<float>(i % 16), static_cast<float>(i % 8), 1,
                                1 } });
    }
    BeginDrawing();
    ClearBackground(BLACK);
    rlDrawRenderBatchActive();
    rlResetRenderStats();
    batch.draw(t);
    const rlRenderStats alone = rlGetRenderStats();
    check(alone.drawCalls == 1 && alone.vertices == 6 * 50000 && alone.flushes == 0,
          "fifty thousand sprites: one draw call of six corners each, and no flush");
    rlResetRenderStats();
    DrawRectangle(0, 0, 4, 4, RED);
    batch.draw(t);
    const rlRenderStats after = rlGetRenderStats();
    check(after.drawCalls == 2 && after.flushes == 1,
          "a rectangle before it: raylib's batch drawn first, then the crowd");
    rlResetRenderStats();
    rmp::ecs::draw_rects(batch.sprites());
    check(rlGetRenderStats().drawCalls == 1, "...and as rectangles, one draw call too");
    EndDrawing();
    rlResetRenderStats();

    // The same crowd, a large one, one that shrinks and one that grows past
    // what its buffers held: the same pixels as raylib's one by one.
    for (const int count : { 50000, 7, 300000 }) {
        std::vector<SpriteInstance> sprites;
        sprites.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            sprites.push_back(
                { .position = { static_cast<float>((i * 7) % WIDTH),
                                static_cast<float>((i * 3) % HEIGHT) },
                  .size = { 2, 2 },
                  .source = { static_cast<float>(i % 15), static_cast<float>(i % 7), 2,
                              2 },
                  .tint = Color{ 255, static_cast<unsigned char>(i % 256), 255, 255 } });
        }
        const auto instanced = ecs_picture([&] {
            batch.clear();
            for (const SpriteInstance &s : sprites) batch.add(s);
            batch.draw(t);
        });
        const auto shared = ecs_picture([&] { rmp::ecs::draw_sprites(t, sprites); });
        const auto by_hand = ecs_picture([&] { sprites_by_hand(t, sprites); });
        const std::string name = "ecs-crowd-" + std::to_string(count);
        check(identical(instanced, by_hand, name) &&
                  identical(shared, by_hand, name + "-shared"),
              name +
                  ": a batch kept across sizes, and the shared buffers, draw raylib's "
                  "pixels");
    }
}

// Nothing to draw with: no picture changes, and nothing is reported.
void a_crowd_with_nothing_draws_nothing() {
    const auto empty = ecs_picture([] {});
    rmp::ecs::SpriteBatch batch;
    batch.add({ .position = { 10, 10 }, .size = { 50, 50 } });
    const Texture2D none{};
    const auto drawn = ecs_picture([&] {
        batch.draw(none);
        rmp::ecs::draw_sprites(none, batch.sprites());
        rmp::ecs::SpriteBatch nothing;
        nothing.draw();
        rmp::ecs::draw_rects({});
    });
    check(identical(drawn, empty, "ecs-nothing"),
          "a texture that is none, and an empty batch, draw nothing");
}

} // namespace

// What RMP_GAME would define: the app's loop asks for it, and this program has a
// main() of its own.
extern "C" void rmp_entry_point_is_declared_exactly_once();
extern "C" void rmp_entry_point_is_declared_exactly_once() {}

int main() {
    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(WIDTH, HEIGHT, "ui_render_test");
    check(IsWindowReady(), "a hidden window opened");
    if (!IsWindowReady()) {
        std::printf("\nFAILED: no window -- under CI this runs inside xvfb-run\n");
        return 1;
    }

    // A GL that can build a shader. 1.1 and 2.1 cannot run the blur, and the
    // software renderer is not a GPU: either one here is the wrong machine.
    const int gl = rlGetVersion();
    std::printf("      rlGetVersion() = %d\n", gl);
    check(gl == RL_OPENGL_33 || gl == RL_OPENGL_43 || gl == RL_OPENGL_ES_20 ||
              gl == RL_OPENGL_ES_30,
          "the context is OpenGL 3.3, 4.3, ES 2.0 or ES 3.0");
    check(rmp::ui::detail::glsl_for(gl) != rmp::ui::detail::Glsl::NONE,
          "...and the backdrop has a dialect of GLSL for it");

    // The blur at once, unless a check says otherwise.
    set_transition(0);
    // And the mechanisms without the framework's own look on top: no button
    // grows and no panel fades in under a check that reads a pixel the frame
    // after. the_framework_look() puts it back for itself.
    {
        rmp::ui::Theme t = rmp::ui::current_theme();
        t.styles.button = {};
        t.styles.panel = {};
        rmp::ui::set_theme(t);
    }

    untouched_without_an_overlay();
    nested_scrolls_clip_to_both();
    blur_zero_is_the_veil();
    dim_half_is_half();
    using rmp::ui::detail::Glsl;
    blurs_in(rmp::ui::detail::blur_shader_source(Glsl::ES_100), "GLSL ES 1.00");
    blurs_in(rmp::ui::detail::blur_shader_source(Glsl::ES_300), "GLSL ES 3.00");
    blurs_in(rmp::ui::detail::blur_shader_source(Glsl::CORE_330), "GLSL 330");
    blurs_in(std::nullopt, "rlGetVersion()'s");
    keeps_every_pixel();
    scales_with_the_interface();
    untaken_translucent();
    shut_down_mid_frame();
    leaves_the_blend_factors();
    blur_under_a_veil();
    eases_in();
    a_shader_that_fails();
    a_scene_with_its_own_texture();
    follows_a_resize();
    follows_an_odd_size();
    what_assets_makes();
    a_ttf_has_its_latin_letters();
    fonts_of_text_files();
    a_fnt_loads_as_any_other_font();
    a_texture_reloads_in_place();
    a_culled_map_is_the_same_picture();
    a_nine_slice_keeps_its_corners();
    a_shadow_falls_under_its_box();
    an_outline_goes_around_the_letters();
    a_skin_is_the_box();
    rich_text_draws_its_letters();
    tails_and_moved_boxes();
    the_framework_look();
    a_full_batch_draws_what_it_filled_with();
    rlgl_counts_what_it_draws();
    a_picture_has_a_number();
    a_menu_nobody_touches_is_not_drawn();
    instanced_sprites_are_raylibs();
    instanced_sprites_keep_the_order();
    a_batch_draws_frame_after_frame();
    a_crowd_is_one_draw_call();
    a_crowd_with_nothing_draws_nothing();

    rmp::ui::detail::set_test_blur_shader(std::nullopt);
    rmp::ui::shutdown();
    // Match app teardown. Both the shared instance buffers and shader
    // belong to this context. Exercise rebuilding them after a reset.
    rmp::app::detail::shutdown_globals();
    a_crowd_is_one_draw_call();
    rmp::app::detail::shutdown_globals();
    rmp::detail::release_all();
    CloseWindow();

    std::printf("\n%s\n", results.failures == 0 ? "PASS" : "FAILED");
    return results.failures == 0 ? 0 : 1;
}
