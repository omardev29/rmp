// ---------------------------------------------------------------------------
// tests/smoke_test.h — what lets CI start the game and look at it.
//
// Lets the headless CI boot the game, render a bounded number of frames and
// exit cleanly (exit code 0) instead of looping until the window is closed.
// Enable it by setting the env var RAY_TEST_MAX_FRAMES=<N> before launching.
// In a normal run the variable is unset and every function here is a no-op, so
// shipped builds behave exactly as if this file did not exist.
//
// Header-only, and intentionally dependency-light, so it compiles on every
// target (desktop, Web, Android, iOS) without wiring extra sources into each
// build system. You normally never need to touch it.
//
// The run's counters are one `inline` variable, so every translation unit that
// includes this header shares it. That is not a detail: with one a file,
// capture_frame() would be reading a frame counter that nothing ever advanced —
// the render gate would go quiet and CI would pass on a blank screen.
//
// Markers emitted (the CI greps for these):
//   RAY_TEST_BOOT_OK      — the game booted and loaded its assets
//   RAY_TEST_BOOT_FAIL    — InitWindow() never got a window; nothing else ran,
//                           or (with "save:") a save did not make it to this
//                           platform's folder and back -- see after_ready()
//                           in src/rmp/app/app.cpp -- or RAY_TEST_WINDOW held
//                           something that is not WIDTHxHEIGHT
//                           (read_test_window() in src/rmp/scene/scene.cpp).
//                           BOOT_OK is not printed then.
//   RAY_TEST_SAVE_OK      — that save round trip worked; printed just before
//                           BOOT_OK under RAY_TEST_MAX_FRAMES or RAY_TEST_SAVE=1
//   RAY_TEST_RENDER_OK    — a frame was read back and actually has content
//   RAY_TEST_RENDER_FAIL  — the frame was blank; something stopped drawing
//   RAY_TEST_DONE_FRAMES  — the frame budget was rendered, exiting cleanly
//   RAY_TEST_REPORTS=<n>  — printed after it by src/rmp/app/app.cpp, not by this
//                           file: how many mistakes of the game's the framework
//                           reported in the run (RMP_REPORT_ONCE); 0 is correct
//   RAY_TEST_SCREENSHOT   — the captured frame was written to the PNG named by
//                           the RAY_TEST_SCREENSHOT environment variable
//
// RAY_TEST_SCREENSHOT=<file.png> writes the LAST frame of the run (the gate reads frame 5)
// back. Under PLATFORM=Memory that is a picture of the game with no window and
// no GPU, which is how the examples job keeps one PNG per example and how a
// change to a game is looked at instead of reasoned about.
//
// Why RAY_TEST_RENDER_OK exists: booting proves the window and the assets are
// fine, and nothing more. A regression that leaves the screen empty — a broken
// shader, a lost texture binding, a draw call that silently no-ops — still
// boots, still exits 0, and used to sail straight through CI.
// ---------------------------------------------------------------------------

#pragma once

#include <raylib.h> // TraceLog, IsWindowReady, LoadImageFromScreen
#include <rlgl.h> // rlDrawRenderBatchActive (declaration only)

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace rmp::smoke_test {

// The run CI asked for, and where it is.
struct Run {
    int frame = 0;
    int max_frames = 0; // 0: until the window is closed
    bool captured = false; // did capture_frame() run this frame?
};
inline Run run;

// An environment variable, or "" when it is not set.
inline std::string from_environment(const std::string &name) {
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): what getenv() hands back, copied at once
    const char *value = std::getenv(name.c_str());
    return value == nullptr ? std::string() : std::string(value);
}

// Call once at startup, before entering the game loop. Reads RAY_TEST_MAX_FRAMES.
inline void begin() {
    const std::string asked = from_environment("RAY_TEST_MAX_FRAMES");
    // What is no number leaves it as it was: 0.
    (void)std::from_chars(std::to_address(asked.begin()), std::to_address(asked.end()),
                          run.max_frames);
}

// Call once after startup. Emits the boot marker the CI greps for.
//
// It reports asset *failures*, not successes, and that is the whole point. The
// marker used to carry the dimensions of a texture the game had loaded, and CI
// insisted they were non-zero — which quietly made "ship at least one image"
// a requirement of the template. A game drawing nothing but shapes could not
// pass, and there is no reason it should not.
//
// Counting failures keeps the check that mattered (iOS once shipped a bundle
// with no resources/ in it, and every texture came back 0x0) without inventing
// one nobody asked for: request nothing, fail nothing, pass.
inline void report_boot(const int assets_failed, const int assets_requested) {
    // IsWindowReady() first, and this was found the hard way: on the DRM job,
    // raylib printed "Failed to initialize EGL device" and then "Failed to
    // initialize platform", and this function printed RAY_TEST_BOOT_OK anyway
    // -- because it only ever logged. There was no window at all, and the
    // marker that CI greps for said the game had booted.
    //
    // A marker that cannot say no is not a gate. This one can.
    if (!IsWindowReady()) {
        TraceLog(LOG_ERROR,
                 "RAY_TEST_BOOT_FAIL no window: InitWindow() did not "
                 "initialise the platform. Look further up for the reason "
                 "-- it is raylib's last WARNING before this line.");
        return;
    }
    // vsync= is what the window was asked for, which is how [window] vsync is
    // checked end to end: the .toml, the generated header, app.cpp, raylib.
    TraceLog(
        LOG_INFO,
        "RAY_TEST_BOOT_OK assets_failed=%d assets_requested=%d testFrames=%d vsync=%d",
        assets_failed, assets_requested, run.max_frames,
        IsWindowState(FLAG_VSYNC_HINT) ? 1 : 0);
}

// Which frame to read back. Not frame 0: the first frames of a fresh swap
// chain are legitimately blank on some drivers, and a flaky gate is worse than
// no gate. Short runs fall back to their last frame.
inline int capture_at() { return run.max_frames > 6 ? 5 : run.max_frames - 1; }

// ---------------------------------------------------------------------------
// A frame read back with LoadImageFromScreen(), the way a person sees it.
//
// rlReadScreenPixels() flips what glReadPixels() returns, because GL's origin
// is the bottom-left corner. The software renderer's read-back is neither
// flipped nor in RGBA order: under PLATFORM=Memory the picture arrives upside
// down with red and blue swapped. Seen in the first screenshots -- purple hills
// came out red, red text came out blue. A hash does not care (it is a
// fingerprint, and the golden one was recorded on the raw bytes); a person
// looking at the picture does, and so does a golden PNG compared pixel by pixel
// (tests/e2e/). Anywhere else the image comes back as it went in.
//
// By value, and returned: ImageFlipVertical() replaces the pixels, so the
// caller keeps what comes back and unloads that.
// ---------------------------------------------------------------------------

// The pixels of a picture read back from the screen: RGBA, eight bits each.
inline std::span<Color> pixels_of(const ::Image &image) {
    return { static_cast<Color *>(image.data),
             static_cast<std::size_t>(image.width) *
                 static_cast<std::size_t>(image.height) };
}

inline ::Image upright(::Image image) {
    if (rlGetVersion() != RL_OPENGL_SOFTWARE || image.data == nullptr) return image;
    for (Color &pixel : pixels_of(image)) std::swap(pixel.r, pixel.b);
    ImageFlipVertical(&image);
    return image;
}

// ---------------------------------------------------------------------------
// Call once per frame, IMMEDIATELY BEFORE EndDrawing().
//
// The placement is load-bearing, in both directions:
//
//   * Not after EndDrawing(). That call ends with SwapScreenBuffer(), so
//     afterwards you are reading the *new* back buffer, whose contents are
//     undefined. Under llvmpipe you tend to get the previous frame and it
//     looks like it works; on Web it is guaranteed to fail. The browser owns
//     the frame loop through emscripten_set_main_loop, so EndDrawing() is
//     where the callback ENDS and control goes back to the browser, which
//     composites — and WebGL clears the drawing buffer on composite unless
//     preserveDrawingBuffer is set. glReadPixels then returns all zeros and
//     this gate would fail a perfectly good build.
//
//     (This used to say the web build uses `-s ASYNCIFY`. It does not, on
//     purpose and at length: see "No ASYNCIFY, on purpose" in rmp_add_game()
//     in CMakeLists.txt. The
//     conclusion was right and the reason was not, which is worse than no
//     reason, because a reader relies on it.)
//
//   * Not without the explicit batch flush. raylib queues draw calls into a
//     render batch and only submits them inside EndDrawing(). Read before that
//     without flushing and all you see is ClearBackground().
// ---------------------------------------------------------------------------
// The screenshot is the LAST frame, not the hashed one. The hash reads frame 5
// so that the golden stays a fixed picture; a screenshot exists to be looked
// at, and at frame 5 nothing has moved yet -- the ball is on the paddle, the
// formation has not marched. RAY_TEST_MAX_FRAMES=30 photographs half a second
// of play.
inline int screenshot_at() { return run.max_frames > 0 ? run.max_frames - 1 : 0; }

inline bool wants_frame() {
    return run.frame == capture_at() || run.frame == screenshot_at();
}

inline void capture_frame() {
    if (run.max_frames <= 0) return; // no-op outside CI
    if (!wants_frame()) return;
    run.captured = true;
    const bool hashing = run.frame == capture_at();
    const bool shooting = run.frame == screenshot_at();

    if (GetRenderWidth() <= 0 || GetRenderHeight() <= 0) {
        TraceLog(LOG_WARNING, "RAY_TEST_RENDER_FAIL reason=zero-sized-framebuffer");
        return;
    }

    rlDrawRenderBatchActive(); // submit queued draws
    ::Image image = LoadImageFromScreen(); // RGBA8, top-left origin
    if (image.data == nullptr) {
        TraceLog(LOG_WARNING, "RAY_TEST_RENDER_FAIL reason=readback-returned-null");
        return;
    }

    // "Background" is the most common colour in the frame, found with a
    // histogram — not the corner pixel. The corner is the obvious choice and it
    // is fragile: any border, letterbox or overscan row makes (0,0) a colour
    // that matches nothing else, and the check then reports ~100% content on a
    // frame that is actually blank. The modal colour is whatever
    // ClearBackground painted, regardless of what the edges do.
    //
    // Colours are bucketed to RGB565: that keeps the histogram a flat 64K array
    // and folds in a dithering tolerance for free.
    //
    // We deliberately do NOT assert a pixel hash. llvmpipe, ANGLE-on-Metal,
    // SwiftShader and mobile GPUs disagree on text antialiasing and texture
    // filtering, so a hash gate would be red on half the matrix for no reason.
    // The hash is logged as a diagnostic only.
    std::vector<std::uint32_t> seen(65536);
    std::uint32_t hash = 2166136261U; // FNV-1a
    for (const Color &pixel : pixels_of(image)) {
        ++seen[((pixel.r >> 3U) << 11U) | ((pixel.g >> 2U) << 5U) | (pixel.b >> 3U)];
        for (const std::uint32_t part : { pixel.r, pixel.g, pixel.b }) {
            hash = (hash ^ part) * 16777619U;
        }
    }
    const std::size_t total = pixels_of(image).size();
    const std::size_t differing = total - *std::ranges::max_element(seen);

    // The picture, when asked for, on the last frame. Upright, for a person;
    // the hash above was taken on the bytes as they came.
    const std::string shot = from_environment("RAY_TEST_SCREENSHOT");
    if (shooting && !shot.empty()) {
        image = upright(image);
        if (ExportImage(image, shot.c_str())) {
            TraceLog(LOG_INFO, "RAY_TEST_SCREENSHOT %s", shot.c_str());
        } else {
            TraceLog(LOG_WARNING, "RAY_TEST_SCREENSHOT_FAIL %s", shot.c_str());
        }
    }
    UnloadImage(image);
    if (!hashing) return; // the screenshot frame: the numbers are frame 5's

    const double ratio = static_cast<double>(differing) / static_cast<double>(total);

    // Lower bound: something was drawn. Upper bound: the "background" is not
    // itself the anomaly (a fully garbage or fully overdrawn frame reads as
    // ~100% differing and is just as broken as a blank one).
    if (ratio > 0.0005 && ratio < 0.98) {
        TraceLog(LOG_INFO,
                 "RAY_TEST_RENDER_OK frame=%d Size=%dx%d pixels=%zu ratio=%.5f hash=%08x",
                 run.frame, image.width, image.height, differing, ratio, hash);
    } else {
        TraceLog(
            LOG_WARNING,
            "RAY_TEST_RENDER_FAIL frame=%d Size=%dx%d pixels=%zu ratio=%.5f hash=%08x "
            "reason=%s",
            run.frame, image.width, image.height, differing, ratio, hash,
            (ratio <= 0.0005) ? "blank-frame" : "no-background-visible");
    }
}

// ---------------------------------------------------------------------------
// The capture, for a frame nobody captured.
//
// A game written with RMP_GAME never sees capture_frame(): the app
// calls it between the last draw and EndDrawing(). A game written with
// RMP_ENTRY_POINT owns its on_frame(), BeginDrawing() and EndDrawing(), and
// nothing of ours runs inside them -- so those games booted, exited, and never
// once had a frame read back. That was every UI example for a phase.
//
// After EndDrawing() the frame is gone on a GPU (the swap hands you an
// undefined back buffer), so this is honest only where the framebuffer is
// memory: under raylib's software renderer, whose SwapScreenBuffer() copies the
// pixels out and leaves them there. That is the platform every headless gate
// runs on, so the entry-point examples get the same gate as the scene ones.
// Anywhere else this stays a no-op and RAY_TEST_RENDER_OK is simply absent,
// which is what it always was for them.
// ---------------------------------------------------------------------------
inline void capture_frame_if_missed() {
    if (run.max_frames <= 0) return;
    if (run.captured) return;
    if (!wants_frame()) return;
    if (rlGetVersion() != RL_OPENGL_SOFTWARE) return;
    capture_frame();
}

// Call once per frame, AFTER drawing. True when the frame budget is spent (and
// says the done marker): the app should end.
inline bool tick() {
    if (run.max_frames <= 0) return false;
    run.captured = false;
    if (++run.frame < run.max_frames) return false;
    TraceLog(LOG_INFO, "RAY_TEST_DONE_FRAMES rendered=%d", run.frame);
    return true;
}

// Has the budget already been spent? Asks without advancing, which is what a
// loop condition needs — the entry point ticks once per frame and then asks
// separately, so a frame is never counted twice or skipped.
inline bool done() { return run.max_frames > 0 && run.frame >= run.max_frames; }

} // namespace rmp::smoke_test
