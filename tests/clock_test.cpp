// ---------------------------------------------------------------------------
// The clock seam (src/rmp/app/clock.cpp): one clock for the game and its menus,
// and a test's way to fix it.
//
// The UI read GetFrameTime() itself, so under a fixed step the game advanced
// by the script while the menus faded and repeat-scrolled by wall time, and no
// e2e run could draw the same frame twice. These say the fixed step reaches
// what the game is handed, what frame_delta() reports, and what the UI
// animates by -- and that nothing changes for a run that fixes nothing.
// ---------------------------------------------------------------------------

#include "doctest.h"

#include "../src/rmp/audio/audio_internal.h"
#include "../src/rmp/internal.h"
#include "../src/rmp/scene/object_internal.h"
#include "../src/rmp/scene/scene_internal.h"
#include "../src/rmp/ui/internal.h"

#include <rmp/app.h>
#include <rmp/config.h>
#include <rmp/object.h> // rmp::Callback
#include <rmp/scene.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <vector>
#include <string>
#include <limits>
#include <optional>
#include <span>
#include <sstream>

namespace {

// Back to the real clock, no seed, no observer, whatever a case did.
struct Fixture {
    Fixture() { reset(); }
    ~Fixture() { reset(); }
    Fixture(const Fixture &) = delete;
    Fixture &operator=(const Fixture &) = delete;

    static void reset() {
        rmp::app::detail::set_fixed_delta(0);
        rmp::app::detail::set_test_seed(std::nullopt);
        rmp::app::detail::set_frame_observer({});
        rmp::ui::detail::set_test_viewport(0, 0);
        rmp::ui::detail::set_test_frame_time(0);
        (void)rmp::app::detail::step_delta();
    }
};

constexpr float STEP = 1.0f / 60;

} // namespace

TEST_SUITE("app: the clock") {
    TEST_CASE_FIXTURE(
        Fixture, "a fixed step is what the game is handed and what frame_delta says") {
        rmp::app::detail::set_fixed_delta(STEP);
        CHECK(rmp::app::detail::step_delta() == STEP);
        CHECK(rmp::app::detail::frame_delta() == STEP);
        // Every frame, not the first one only.
        CHECK(rmp::app::detail::step_delta() == STEP);
        CHECK(rmp::app::detail::frame_delta() == STEP);
    }

    TEST_CASE_FIXTURE(Fixture, "the UI animates by the same number") {
        rmp::app::detail::set_fixed_delta(STEP);
        (void)rmp::app::detail::step_delta();
        CHECK(rmp::ui::detail::frame_time() == STEP);
        rmp::app::detail::set_fixed_delta(1.0f / 240);
        (void)rmp::app::detail::step_delta();
        CHECK(rmp::ui::detail::frame_time() == 1.0f / 240);
    }

    TEST_CASE_FIXTURE(Fixture, "a headless layout test still sees no time at all") {
        rmp::app::detail::set_fixed_delta(STEP);
        (void)rmp::app::detail::step_delta();
        rmp::ui::detail::set_test_viewport(800, 450);
        CHECK(rmp::ui::detail::frame_time() == 0.0f);
    }

    TEST_CASE_FIXTURE(Fixture,
                      "a headless test can let time go by, and only a headless one") {
        rmp::ui::detail::set_test_viewport(800, 450);
        rmp::ui::detail::set_test_frame_time(0.25f);
        CHECK(rmp::ui::detail::frame_time() == 0.25f);
        // Nothing below zero: time does not run backwards.
        rmp::ui::detail::set_test_frame_time(-1);
        CHECK(rmp::ui::detail::frame_time() == 0.0f);
        // Outside test mode it is the game's clock, whatever a test set.
        rmp::ui::detail::set_test_frame_time(0.25f);
        rmp::ui::detail::set_test_viewport(0, 0);
        rmp::app::detail::set_fixed_delta(STEP);
        (void)rmp::app::detail::step_delta();
        CHECK(rmp::ui::detail::frame_time() == STEP);
    }

    TEST_CASE_FIXTURE(Fixture, "a fixed step is still clamped by [app] max_delta") {
        rmp::app::detail::set_fixed_delta(1.0f);
        const float step = rmp::app::detail::step_delta();
        if (RMP_MAX_DELTA > 0) {
            CHECK(step == doctest::Approx(RMP_MAX_DELTA));
        } else {
            CHECK(step == 1.0f);
        }
        CHECK(rmp::app::detail::frame_delta() == step);
    }

    TEST_CASE("a reading that is no number of seconds is no time at all") {
        // tests/property/app_prop.cpp's counterexamples: NaN under a ceiling
        // of 1 was NaN, and NaN steps make every position they touch NaN; and
        // +inf with the ceiling off was +inf.
        using rmp::app::detail::clamp_delta;
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        CHECK(clamp_delta(nan, 1.0f) == 0.0f);
        CHECK(clamp_delta(nan, 0.0f) == 0.0f);
        CHECK(clamp_delta(-inf, 1.0f) == 0.0f);
        CHECK(clamp_delta(-STEP, 1.0f) == 0.0f);
        CHECK(clamp_delta(inf, 0.0f) == 0.0f);
        // A ceiling cuts +inf to itself, as it cuts any longer frame.
        CHECK(clamp_delta(inf, 0.05f) == 0.05f);
        CHECK(clamp_delta(3.0f, 0.05f) == 0.05f);
        // A ceiling that is no positive number of seconds is no ceiling.
        for (const float off : { 0.0f, -1.0f, nan, inf }) {
            CHECK(clamp_delta(3.0f, off) == 3.0f);
            CHECK(clamp_delta(STEP, off) == STEP);
            CHECK(clamp_delta(inf, off) == 0.0f);
        }
        // And inside the ceiling a reading is what it was.
        CHECK(clamp_delta(STEP, 0.05f) == STEP);
        CHECK(clamp_delta(0.05f, 0.05f) == 0.05f);
    }

    TEST_CASE_FIXTURE(Fixture,
                      "a fixed step that is no number of seconds is the real clock") {
        // set_fixed_delta(+inf) was a step of inf, which [app] max_delta then
        // cut to 0.05 a frame whatever the machine took; NaN is refused too.
        for (const float bad : { std::numeric_limits<float>::infinity(),
                                 std::numeric_limits<float>::quiet_NaN() }) {
            rmp::app::detail::set_fixed_delta(STEP);
            rmp::app::detail::set_fixed_delta(bad);
            CHECK(rmp::app::detail::step_delta() == 0.0f);
            CHECK(rmp::app::detail::frame_delta() == 0.0f);
        }
    }

    TEST_CASE_FIXTURE(Fixture, "0, or less, is the real clock -- no window, no time") {
        rmp::app::detail::set_fixed_delta(STEP);
        (void)rmp::app::detail::step_delta();
        rmp::app::detail::set_fixed_delta(0);
        CHECK(rmp::app::detail::step_delta() == 0.0f);
        CHECK(rmp::app::detail::frame_delta() == 0.0f);
        rmp::app::detail::set_fixed_delta(-1);
        CHECK(rmp::app::detail::step_delta() == 0.0f);
    }

    TEST_CASE_FIXTURE(Fixture,
                      "with no runner stepping, the frame is still timed -- a plain "
                      "raylib loop's menus fade and its notices go") {
        rmp::app::detail::forget_steps_for_tests();
        // The fixed step stands in for what raylib timed: there is no window.
        rmp::app::detail::set_fixed_delta(STEP);
        CHECK(rmp::app::detail::frame_delta() == STEP);
        CHECK(rmp::ui::detail::frame_time() == STEP);
        // Clamped as a step is.
        rmp::app::detail::set_fixed_delta(1.0f);
        if (RMP_MAX_DELTA > 0) {
            CHECK(rmp::app::detail::frame_delta() == doctest::Approx(RMP_MAX_DELTA));
        } else {
            CHECK(rmp::app::detail::frame_delta() == 1.0f);
        }
        // Once a runner steps, its number is the frame's, whatever the clock
        // says after it.
        rmp::app::detail::set_fixed_delta(STEP);
        (void)rmp::app::detail::step_delta();
        rmp::app::detail::set_fixed_delta(1.0f / 240);
        CHECK(rmp::app::detail::frame_delta() == STEP);
    }

    TEST_CASE_FIXTURE(Fixture, "the test seed is kept until it is taken back") {
        CHECK_FALSE(rmp::app::detail::test_seed().has_value());
        rmp::app::detail::set_test_seed(std::uint64_t{ 1 });
        CHECK(rmp::app::detail::test_seed() == std::optional<std::uint64_t>(1));
        rmp::app::detail::set_test_seed(std::nullopt);
        CHECK_FALSE(rmp::app::detail::test_seed().has_value());
    }

    TEST_CASE_FIXTURE(Fixture,
                      "the frame observer is told once a frame, and can be taken away") {
        int told = 0;
        rmp::app::detail::set_frame_observer([&told] { ++told; });
        rmp::app::detail::frame_ended();
        rmp::app::detail::frame_ended();
        CHECK(told == 2);
        rmp::app::detail::set_frame_observer({});
        rmp::app::detail::frame_ended();
        CHECK(told == 2);
    }
}

// ---------------------------------------------------------------------------
// The window's pace: minimized draws nothing and keeps moving; unfocused under
// [window] pause_unfocused stops the scenes, the clock and the sound.
// ---------------------------------------------------------------------------

namespace {

struct Window {
    bool minimized = false;
    bool focused = true;
};

Window &window() {
    static Window w;
    return w;
}

// What the scene on the stack was told, in order: S for _suspend, R for _resume.
std::string &said() {
    static std::string text;
    return text;
}

struct Watched : rmp::Scene {
    void _suspend() override { said() += 'S'; }
    void _resume() override { said() += 'R'; }
};

// A scene on the stack, a fake window and a fake sound device, and everything
// put back after: the pace, the stack, the audio.
struct Paced {
    Paced() {
        rmp::app::detail::reset_pace_for_tests();
        window() = {};
        rmp::app::detail::set_window_state_provider([](rmp::app::detail::WindowState &w) {
            w.minimized = window().minimized;
            w.focused = window().focused;
        });
        rmp::audio::detail::reset_for_tests();
        said().clear();
        rmp::scenes::detail::start(std::make_unique<Watched>());
        rmp::app::detail::set_fixed_delta(STEP);
    }
    ~Paced() {
        rmp::scenes::detail::shutdown();
        rmp::audio::detail::reset_for_tests();
        rmp::app::detail::reset_pace_for_tests();
        rmp::app::detail::set_fixed_delta(0);
        // raylib's window again: the provider outlived every Paced test, and
        // the "no provider" case below read this fake instead of raylib.
        rmp::app::detail::set_window_state_provider({});
    }
    Paced(const Paced &) = delete;
    Paced &operator=(const Paced &) = delete;

    // One frame as the runner takes it: the pace, then the step.
    static float frame() {
        rmp::app::detail::begin_pace();
        return rmp::app::detail::step_delta();
    }
};

// The real clock, faked: a time that only moves when the test says, a window
// that is open, and every wait recorded. Put back to raylib's after.
struct Clocked {
    Clocked() {
        rmp::app::detail::reset_pace_for_tests();
        rmp::app::detail::set_fixed_delta(0);
        reading.window = true;
        rmp::app::detail::set_clock_provider(
            [this](rmp::app::detail::ClockReading &r) { r = reading; },
            [this](double seconds) { waits.push_back(seconds); });
    }
    ~Clocked() {
        rmp::app::detail::set_clock_provider({}, {});
        rmp::app::detail::reset_pace_for_tests();
        rmp::app::detail::set_fixed_delta(0);
    }
    Clocked(const Clocked &) = delete;
    Clocked &operator=(const Clocked &) = delete;
    Clocked(Clocked &&) = delete;
    Clocked &operator=(Clocked &&) = delete;

    rmp::app::detail::ClockReading reading;
    std::vector<double> waits;
};

} // namespace

TEST_SUITE("app: the window's pace") {
    TEST_CASE_FIXTURE(Paced, "a focused window updates and draws, and nothing is held") {
        CHECK(frame() == STEP);
        const rmp::app::detail::Pace p = rmp::app::detail::pace();
        CHECK(p.update);
        CHECK(p.draw);
        CHECK(said().empty());
        CHECK_FALSE(rmp::audio::detail::paused_all());
    }

    TEST_CASE_FIXTURE(Paced, "minimized: the world moves and nothing is drawn") {
        window().minimized = true;
        window().focused = false;
        CHECK(frame() == STEP);
        CHECK(rmp::app::detail::pace().update);
        CHECK_FALSE(rmp::app::detail::pace().draw);
        // pause_unfocused is off: no pause, no suspend, the music goes on.
        CHECK(said().empty());
        CHECK_FALSE(rmp::audio::detail::paused_all());
        window() = {};
        CHECK(frame() == STEP);
        CHECK(rmp::app::detail::pace().draw);
    }

    TEST_CASE_FIXTURE(Paced, "unfocused without pause_unfocused changes nothing") {
        window().focused = false;
        CHECK(frame() == STEP);
        CHECK(rmp::app::detail::pace().update);
        CHECK(rmp::app::detail::pace().draw);
        CHECK(said().empty());
    }

    TEST_CASE_FIXTURE(Paced,
                      "pause_unfocused: the scene, the clock and the sound stop, once") {
        rmp::app::detail::set_pause_unfocused(true);
        CHECK(rmp::app::detail::pause_unfocused());
        CHECK(frame() == STEP);
        window().focused = false;
        CHECK(frame() == 0.0f);
        CHECK(rmp::app::detail::frame_delta() == 0.0f);
        CHECK_FALSE(rmp::app::detail::pace().update);
        // The last picture stays: it is still drawn.
        CHECK(rmp::app::detail::pace().draw);
        CHECK(said() == "S");
        CHECK(rmp::audio::detail::paused_all());
        // Still out of focus: no second suspend, the clock still stands.
        CHECK(frame() == 0.0f);
        CHECK(frame() == 0.0f);
        CHECK(said() == "S");
    }

    TEST_CASE_FIXTURE(Paced,
                      "back in focus: resumed, and the first step is 0, then real") {
        rmp::app::detail::set_pause_unfocused(true);
        window().focused = false;
        (void)frame();
        window().focused = true;
        CHECK(frame() == 0.0f); // no giant step on the way back
        CHECK(said() == "SR");
        CHECK_FALSE(rmp::audio::detail::paused_all());
        CHECK(rmp::app::detail::pace().update);
        CHECK(frame() == STEP);
        CHECK(frame() == STEP);
        CHECK(said() == "SR");
    }

    TEST_CASE_FIXTURE(Paced,
                      "minimized under pause_unfocused is a pause with nothing drawn") {
        rmp::app::detail::set_pause_unfocused(true);
        window().minimized = true; // a window that says it still has focus
        CHECK(frame() == 0.0f);
        CHECK_FALSE(rmp::app::detail::pace().update);
        CHECK_FALSE(rmp::app::detail::pace().draw);
        CHECK(said() == "S");
    }

    TEST_CASE_FIXTURE(Paced, "pause and resume of the sound are a pair, and idempotent") {
        rmp::audio::detail::pause_all();
        rmp::audio::detail::pause_all();
        CHECK(rmp::audio::detail::paused_all());
        rmp::audio::detail::resume_all();
        CHECK_FALSE(rmp::audio::detail::paused_all());
        rmp::audio::detail::resume_all();
        CHECK_FALSE(rmp::audio::detail::paused_all());
    }

    TEST_CASE_FIXTURE(Paced, "a skipped frame waits for nothing under a fixed step") {
        rmp::app::detail::frame_skipped(10.0); // would be ten seconds on the real clock
        CHECK(frame() == STEP);
        rmp::app::detail::frame_drawn();
        rmp::app::detail::frame_drawn();
        CHECK(frame() == STEP);
    }

    TEST_CASE("on the real clock a skipped frame waits, and the next step is timed by "
              "the clock") {
        rmp::app::detail::reset_pace_for_tests();
        rmp::app::detail::set_fixed_delta(0);
        (void)rmp::app::detail::step_delta();
        rmp::app::detail::frame_skipped(0.002);
        const float step = rmp::app::detail::step_delta();
        CHECK(std::isfinite(step));
        CHECK(step >= 0.0f);
        rmp::app::detail::frame_drawn();
        rmp::app::detail::frame_drawn();
        rmp::app::detail::reset_pace_for_tests();
    }

    TEST_CASE("on the real clock a skipped frame waits what it is told, and only there") {
        Clocked c;
        rmp::app::detail::frame_skipped(0.25);
        CHECK(c.waits == std::vector<double>{ 0.25 });
        rmp::app::detail::frame_skipped(0.0); // nothing to wait for
        rmp::app::detail::frame_skipped(-1.0);
        CHECK(c.waits.size() == 1);
        rmp::app::detail::set_fixed_delta(STEP); // a fixed step waits for nothing
        rmp::app::detail::frame_skipped(0.25);
        CHECK(c.waits.size() == 1);
        rmp::app::detail::set_fixed_delta(0);
        c.reading.window = false; // and nor does a run with no window
        rmp::app::detail::frame_skipped(0.25);
        CHECK(c.waits.size() == 1);
    }

    TEST_CASE("after a skipped frame the step is timed from the last one, until two "
              "frames are drawn") {
        Clocked c;
        c.reading.now = 10.0;
        (void)rmp::app::detail::step_delta(); // the mark: 10 s
        rmp::app::detail::frame_skipped(0.0);
        c.reading.now = 10.05;
        CHECK(rmp::app::detail::step_delta() == doctest::Approx(0.05f));
        rmp::app::detail::frame_drawn(); // one drawn: still the clock's
        c.reading.now = 10.08;
        CHECK(rmp::app::detail::step_delta() == doctest::Approx(0.03f));
        rmp::app::detail::frame_drawn(); // two: raylib's frame time again (0, headless)
        c.reading.now = 11.0;
        CHECK(rmp::app::detail::step_delta() == 0.0f);
    }

    TEST_CASE("a skipped frame before any step is raylib's frame, not the clock's") {
        // The mark is the last step's time, and before the first step there is
        // none: the clock's reading is not a step, however far it has gone.
        Clocked c;
        rmp::app::detail::frame_skipped(0.0);
        c.reading.now = 50.0;
        CHECK(rmp::app::detail::step_delta() == 0.0f); // raylib's, headless
        rmp::app::detail::frame_skipped(0.0); // now there is a mark: 50 s
        c.reading.now = 50.02;
        CHECK(rmp::app::detail::step_delta() == doctest::Approx(0.02f));
    }

    TEST_CASE("every step counts one frame") {
        const Clocked c; // the fake clock, for the test's length
        rmp::app::detail::set_fixed_delta(STEP);
        (void)rmp::app::detail::step_delta();
        const std::uint64_t first = rmp::app::detail::frame_number();
        CHECK(first > 0);
        for (std::uint64_t i = 1; i <= 3; ++i) {
            (void)rmp::app::detail::step_delta();
            CHECK(rmp::app::detail::frame_number() == first + i);
        }
    }

    TEST_CASE(
        "reset_pace_for_tests() leaves no pause, no hold and no first zero behind") {
        const Clocked c; // the fake clock, for the test's length
        rmp::app::detail::set_pause_unfocused(!rmp::app::detail::pause_unfocused());
        rmp::app::detail::set_window_state_provider(
            [](rmp::app::detail::WindowState &w) { w.focused = false; });
        rmp::app::detail::set_pause_unfocused(true);
        rmp::app::detail::begin_pace(); // paused: held
        rmp::app::detail::reset_pace_for_tests();
        CHECK(rmp::app::detail::pause_unfocused() == (RMP_WINDOW_PAUSE_UNFOCUSED != 0));
        rmp::app::detail::set_window_state_provider({});
        rmp::app::detail::set_fixed_delta(STEP);
        rmp::app::detail::begin_pace(); // focused: no edge out of a pause
        CHECK(rmp::app::detail::step_delta() == STEP);
        CHECK(rmp::app::detail::step_delta() == STEP);
        rmp::app::detail::set_fixed_delta(0);
    }

    TEST_CASE(
        "with no provider the state is raylib's: focused, not minimized, headless") {
        rmp::app::detail::reset_pace_for_tests();
        const rmp::app::detail::WindowState w = rmp::app::detail::window_state();
        CHECK_FALSE(w.minimized);
        CHECK(w.focused);
    }

    TEST_CASE("an empty stack is suspended and resumed without a scene") {
        rmp::scenes::detail::suspend_top();
        rmp::scenes::detail::resume_top();
        CHECK_FALSE(rmp::scenes::detail::running());
    }
}

// ---------------------------------------------------------------------------
// The vsync watch: a game whose [window] vsync nothing
// waits for -- WSLg, a remote desktop -- drew as fast as it could, and what
// moved tore into bands. Seen 2026-12-11 on WSLg: a white box flashing as it
// moved, on GLFW and RGFW, X11 and Wayland, while every frame read back was
// drawn right.
// ---------------------------------------------------------------------------

namespace {

// The watch on a screen of the test's, every frame `frame` seconds long.
struct OnScreen {
    float frame = 0;
    int refresh = 60;
    std::vector<int> caps;

    OnScreen() {
        rmp::app::detail::reset_vsync_watch_for_tests();
        rmp::app::detail::reset_pace_for_tests();
        rmp::app::detail::set_fixed_delta(0);
        rmp::app::detail::set_vsync_provider(
            [this](rmp::app::detail::VsyncReading &r) {
                r.frame = frame;
                r.refresh = refresh;
            },
            [this](int fps) { caps.push_back(fps); });
    }
    ~OnScreen() {
        rmp::app::detail::reset_vsync_watch_for_tests();
        rmp::app::detail::reset_pace_for_tests();
    }
    OnScreen(const OnScreen &) = delete;
    OnScreen &operator=(const OnScreen &) = delete;
};

// Frames drawn, each one handed to the watch, as draw_frame() does.
void draw_frames(int frames, bool asked = true) {
    for (int i = 0; i < frames; ++i) {
        rmp::app::detail::frame_drawn();
        rmp::app::detail::watch_vsync(asked);
    }
}

constexpr int WATCHED_FRAMES =
    rmp::app::detail::VSYNC_WARMUP + rmp::app::detail::VSYNC_SAMPLES;

} // namespace

TEST_SUITE("app: the vsync watch") {
    TEST_CASE("frames under half a refresh are a vsync nobody waits for") {
        const std::vector<float> fast(31, 0.002F);
        CHECK(rmp::app::detail::vsync_cap(fast, 60) == 60);
        CHECK(rmp::app::detail::vsync_cap(fast, 144) == 144);
        // At the refresh, or slower: vsync is working, or the game is heavy.
        const std::vector<float> paced(31, 1.0F / 60);
        CHECK(rmp::app::detail::vsync_cap(paced, 60) == 0);
        const std::vector<float> heavy(31, 0.04F);
        CHECK(rmp::app::detail::vsync_cap(heavy, 60) == 0);
        // A 144 Hz screen that waits: 6.9 ms is not under 3.5.
        const std::vector<float> at_144(31, 1.0F / 144);
        CHECK(rmp::app::detail::vsync_cap(at_144, 144) == 0);
        // Exactly half a refresh is not under it.
        const std::vector<float> half(31, 0.5F / 60);
        CHECK(rmp::app::detail::vsync_cap(half, 60) == 0);
    }

    TEST_CASE("the median is of the frames handed over, in whatever order they came") {
        // Sixteen fast of thirty-one, and a slow one in the middle of the list.
        std::vector<float> mixed(31, 0.002F);
        for (std::size_t i = 8; i < 23; ++i) mixed[i] = 0.04F;
        CHECK(rmp::app::detail::vsync_cap(mixed, 60) == 60);
        // Fewer: those, and not what lies after them.
        std::vector<float> few(31, 0.002F);
        std::ranges::fill_n(few.begin(), 5, 0.04F);
        CHECK(rmp::app::detail::vsync_cap(std::span(few).first(5), 60) == 0);
        CHECK(rmp::app::detail::vsync_cap(std::span(few).last(1), 60) == 60);
        // More: the first thirty-one.
        std::vector<float> many(40, 0.002F);
        std::ranges::fill_n(many.begin(), 16, 0.04F);
        CHECK(rmp::app::detail::vsync_cap(many, 60) == 0);
        // A clock too coarse to see a frame is a screen nobody waits for.
        CHECK(rmp::app::detail::vsync_cap(std::vector<float>(31, 0.0F), 60) == 60);
    }

    TEST_CASE("the median decides, not a few frames either way") {
        std::vector<float> mostly_paced(31, 1.0F / 60);
        for (int i = 0; i < 15; ++i) mostly_paced[static_cast<std::size_t>(i)] = 0.001F;
        CHECK(rmp::app::detail::vsync_cap(mostly_paced, 60) == 0);
        std::vector<float> mostly_fast(31, 0.001F);
        for (int i = 0; i < 15; ++i) mostly_fast[static_cast<std::size_t>(i)] = 0.5F;
        CHECK(rmp::app::detail::vsync_cap(mostly_fast, 60) == 60);
    }

    TEST_CASE("an unknown screen, no frames, or no number decide nothing") {
        const std::vector<float> fast(31, 0.002F);
        CHECK(rmp::app::detail::vsync_cap(fast, 0) == 0);
        CHECK(rmp::app::detail::vsync_cap(fast, -60) == 0);
        CHECK(rmp::app::detail::vsync_cap({}, 60) == 0);
        const std::vector<float> nan(31, std::numeric_limits<float>::quiet_NaN());
        CHECK(rmp::app::detail::vsync_cap(nan, 60) == 0);
        const std::vector<float> negative(31, -0.01F);
        CHECK(rmp::app::detail::vsync_cap(negative, 60) == 0);
    }

    TEST_CASE("a game nothing paces is capped at the screen's rate, once") {
        OnScreen w;
        w.frame = 0.0015F;
        draw_frames(WATCHED_FRAMES - 1);
        CHECK(w.caps.empty()); // one sample short
        CHECK(rmp::app::detail::vsync_capped() == 0);
        draw_frames(1);
        REQUIRE(w.caps.size() == 1);
        CHECK(w.caps[0] == 60);
        CHECK(rmp::app::detail::vsync_capped() == 60);
        draw_frames(WATCHED_FRAMES * 3); // decided: it never asks again
        CHECK(w.caps.size() == 1);
    }

    TEST_CASE("the cap is said once, with how fast the frames came") {
        static std::vector<std::string> said;
        said.clear();
        OnScreen w;
        w.frame = 0.0015F;
        // NOLINTNEXTLINE(custom-rmp-raw-pointer): raylib's TraceLogCallback, a C signature
        SetTraceLogCallback([](const int level, const char *text, va_list args) {
            std::array<char, 512> line{};
            std::vsnprintf(line.data(), line.size(), text, args);
            if (level == LOG_WARNING) said.emplace_back(line.data());
        });
        draw_frames(WATCHED_FRAMES * 3);
        SetTraceLogCallback(nullptr);
        REQUIRE(said.size() == 1);
        CHECK(said[0].find("every 1.50 ms on a 60 Hz screen") != std::string::npos);
        CHECK(said[0].ends_with("Capped at 60 frames a second."));
    }

    TEST_CASE("a game the screen paces is left alone, and stays left alone") {
        OnScreen w;
        w.frame = 1.0F / 60;
        draw_frames(WATCHED_FRAMES);
        CHECK(w.caps.empty());
        CHECK(rmp::app::detail::vsync_capped() == 0);
        w.frame = 0.001F; // decided already: later frames change nothing
        draw_frames(WATCHED_FRAMES);
        CHECK(w.caps.empty());
    }

    TEST_CASE("not asked, under a fixed step, or on a screen of no known rate: no cap") {
        {
            OnScreen w;
            w.frame = 0.001F;
            draw_frames(WATCHED_FRAMES * 2, false); // [window] fps set, or the web
            CHECK(w.caps.empty());
        }
        {
            OnScreen w;
            w.frame = 0.001F;
            rmp::app::detail::set_fixed_delta(1.0F / 60); // the e2e driver, the smoke run
            draw_frames(WATCHED_FRAMES * 2);
            CHECK(w.caps.empty());
            rmp::app::detail::set_fixed_delta(0);
        }
        {
            OnScreen w;
            w.frame = 0.001F;
            w.refresh = 0; // PLATFORM=Memory, a screen that says nothing
            draw_frames(WATCHED_FRAMES);
            CHECK(w.caps.empty());
            CHECK(rmp::app::detail::vsync_capped() == 0);
        }
    }

    TEST_CASE("a frame timed across a skipped one starts the count again") {
        OnScreen w;
        w.frame = 0.001F;
        draw_frames(WATCHED_FRAMES - 1);
        rmp::app::detail::frame_skipped(0); // minimized: no wait under the test
        draw_frames(1); // the first frame after it: raylib timed it across the skip
        CHECK(w.caps.empty());
        draw_frames(WATCHED_FRAMES - 1);
        CHECK(w.caps.empty());
        draw_frames(2);
        CHECK(w.caps.size() == 1);
    }
}

// ---------------------------------------------------------------------------
// The frame record (src/rmp/internal.h): what `rmp run perf` reads when the
// game ends -- how long each drawn frame took, after a header.
// ---------------------------------------------------------------------------

namespace {

// The counter `rmp run perf --verbose` puts in front of malloc(), as the framework finds it:
// by its name, in what is loaded. The program's own here (ENABLE_EXPORTS, CMakeLists.txt).
struct FakeCounter {
    std::array<std::uint64_t, 3> numbers{};
    std::vector<int> asked;
    bool listening = false;
};
FakeCounter counter;

// A clock that moves when the test says, a header the test chose, and the
// record ended however the case went.
struct Recorded {
    Recorded() {
        rmp::app::detail::reset_pace_for_tests();
        rmp::app::detail::set_fixed_delta(0);
        rmp::app::detail::set_clock_provider(
            [this](rmp::app::detail::ClockReading &r) { r.now = now; }, [](double) {});
        rmp::app::detail::set_frame_record_provider(
            [](rmp::app::detail::FrameRecordHeader &h) {
                h = { .refresh = 144,
                      .vsync = true,
                      .fps = 0,
                      .capped = 144,
                      .dpi = 1.5F,
                      .batch_quads = 8192,
                      .batch_buffers = 1,
                      .batch_draw_calls = 256 };
            });
        // Each frame's sample: what the test says the frame drew, counted
        // from the provider's own calls.
        rmp::app::detail::set_frame_sample_provider(
            [this](rmp::app::detail::FrameSample &s) {
                ++samples;
                s = { .draws = samples,
                      .vertices = samples * 100,
                      .flushes = 1,
                      .objects = static_cast<int>(samples) * 10,
                      .scenes = 1 };
            });
        rmp::app::detail::set_heap_provider([](rmp::app::detail::HeapCount &, bool) {});
        rmp::detail::release_all();
    }
    ~Recorded() {
        rmp::app::detail::begin_frame_record({});
        rmp::app::detail::set_frame_record_provider({});
        rmp::app::detail::set_frame_sample_provider({});
        rmp::app::detail::set_heap_provider({});
        rmp::detail::release_all();
        rmp::app::detail::set_clock_provider({}, {});
        rmp::app::detail::reset_pace_for_tests();
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
    Recorded(const Recorded &) = delete;
    Recorded &operator=(const Recorded &) = delete;
    Recorded(Recorded &&) = delete;
    Recorded &operator=(Recorded &&) = delete;

    void draw_at(double seconds) {
        now = seconds;
        rmp::app::detail::frame_drawn();
    }
    [[nodiscard]] std::string written() const {
        const std::ifstream in(path);
        std::stringstream all;
        all << in.rdbuf();
        return all.str();
    }

    double now = 0;
    unsigned samples = 0;
    // Of this run alone: mutation testing starts this program several times at once, and
    // one run read another's record.
    std::string path =
        (std::filesystem::temp_directory_path() /
         ("rmp_clock_test_" + std::to_string(std::random_device{}()) + ".txt"))
            .string();
};

// A texture in the resource table, made here and never uploaded.
rmp::Texture held_texture(std::string_view name, int width, int height) {
    return rmp::Texture{ rmp::detail::adopt_named(
        rmp::detail::ResourceKind::TEXTURE, name, 0,
        Texture2D{ .id = 0,
                   .width = width,
                   .height = height,
                   .mipmaps = 1,
                   .format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 }) };
}

} // namespace

TEST_SUITE("app: the frame record") {
    TEST_CASE_FIXTURE(Recorded, "each drawn frame is the time from the one before") {
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0); // the first: nothing before it to time it from
        draw_at(1.016);
        draw_at(1.05);
        const std::span<const float> frames = rmp::app::detail::recorded_frames();
        REQUIRE(frames.size() == 2);
        CHECK(frames[0] == doctest::Approx(0.016).epsilon(1e-4));
        CHECK(frames[1] == doctest::Approx(0.034).epsilon(1e-4));
    }

    TEST_CASE_FIXTURE(Recorded, "a skipped frame starts the count again") {
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0);
        draw_at(1.016);
        rmp::app::detail::frame_skipped(0); // minimized: the wait is not a frame
        draw_at(5.0);
        draw_at(5.02);
        const std::span<const float> frames = rmp::app::detail::recorded_frames();
        REQUIRE(frames.size() == 2);
        CHECK(frames[1] == doctest::Approx(0.02).epsilon(1e-4));
    }

    TEST_CASE_FIXTURE(Recorded,
                      "the end writes the header and a line a frame in milliseconds") {
        rmp::app::detail::begin_frame_record(path);
        draw_at(2.0);
        draw_at(2.0125);
        draw_at(2.025);
        CHECK(rmp::app::detail::end_frame_record());
        // The begin reads a sample to start the counts afresh (1), then one a
        // frame (2, 3, 4): the first frame has none before it to time it from.
        CHECK(written() ==
              "rmp-perf 3\nrefresh 144\nvsync 1\nfps 0\ncapped 144\ndpi 1.50\n"
              "batch 8192 1 256\ntextures 0 0\nlargest 0 0 0 \nrender_textures 0 0\n"
              "fonts 0 0\nshaders 0\nsounds 0 0\nmusic 0\nimages 0 0\nstack 0 0\n"
              "heap 0 0 0\nframes 2\n"
              "12.5000 3 300 1 30 1 0\n12.5000 4 400 1 40 1 0\n");
        // Written once: the record is over.
        CHECK(rmp::app::detail::recorded_frames().empty());
        CHECK(rmp::app::detail::recorded_samples().empty());
        std::filesystem::remove(path);
        CHECK(rmp::app::detail::end_frame_record());
        CHECK_FALSE(std::filesystem::exists(path));
    }

    // The counter as a test's: every ask of the heap is ten more, and what the record
    // itself keeps is asked with the counting off.
    TEST_CASE_FIXTURE(Recorded, "the heap's count is each frame's own, and the most") {
        int asked = 0;
        bool counting = true;
        rmp::app::detail::set_heap_provider(
            [&](rmp::app::detail::HeapCount &h, const bool on) {
                if (counting) asked += 10;
                counting = on;
                h = { .counted = true,
                      .allocations = static_cast<std::uint64_t>(asked),
                      .held = 2048,
                      .most = 5000000000 };
            });
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0);
        draw_at(1.016);
        draw_at(1.032);
        const auto kept = rmp::app::detail::recorded_samples();
        REQUIRE(kept.size() == 2);
        CHECK(kept[0].allocations == 10);
        CHECK(kept[1].allocations == 10);
        CHECK(counting); // between two frames it is the game's turn
        CHECK(rmp::app::detail::end_frame_record());
        CHECK_FALSE(counting);
        CHECK(written().find("\nheap 1 5000000000 2048\n") != std::string::npos);
    }

#if defined(RMP_TEST_HEAP_COUNTER)
    TEST_CASE_FIXTURE(Recorded, "the counter in front of malloc() is found by its name") {
        rmp::app::detail::set_heap_provider({});
        counter = { .numbers = { 7, 300, 900 }, .asked = {}, .listening = true };
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0);
        counter.numbers = { 12, 400, 950 };
        draw_at(1.016);
        CHECK(rmp::app::detail::end_frame_record());
        counter.listening = false;
        // Off while the record is written in, on for the game between two frames.
        CHECK(counter.asked == std::vector{ 0, 1, 0, 1, 0, 1, 0 });
        const std::string text = written();
        CHECK(text.find("\nheap 1 950 400\n") != std::string::npos);
        CHECK(text.ends_with(" 5\n"));
    }
#endif

    TEST_CASE_FIXTURE(Recorded, "each recorded frame keeps the counts it drew and held") {
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0);
        draw_at(1.016);
        rmp::app::detail::frame_skipped(0);
        draw_at(5.0); // after a skip: not timed, and its counts not kept
        draw_at(5.02);
        const std::span<const float> frames = rmp::app::detail::recorded_frames();
        const auto kept = rmp::app::detail::recorded_samples();
        REQUIRE(kept.size() == frames.size());
        REQUIRE(kept.size() == 2);
        CHECK(kept[0].draws == 3);
        CHECK(kept[0].vertices == 300);
        CHECK(kept[0].objects == 30);
        CHECK(kept[1].draws == 5);
        CHECK(kept[1].scenes == 1);
        // Read every frame, the skipped one's too: a frame's counts are its own.
        CHECK(samples == 5);
    }

    TEST_CASE_FIXTURE(Recorded,
                      "the resources are written at their most, and the heaviest") {
        rmp::app::detail::begin_frame_record(path);
        rmp::Texture big = held_texture("sprites/big atlas.png", 64, 64);
        draw_at(1.0);
        rmp::Texture small = held_texture("small.png", 8, 8);
        draw_at(1.016); // two textures held: the most
        big = {};
        small = {};
        const rmp::Texture later = held_texture("later.png", 16, 16);
        draw_at(1.032); // one, lighter: the most stays
        CHECK(rmp::app::detail::end_frame_record());
        const std::string text = written();
        CHECK(text.find("\ntextures 2 16640\n") != std::string::npos);
        // A name with a space is the rest of its line.
        CHECK(text.find("\nlargest 64 64 16384 sprites/big atlas.png\n") !=
              std::string::npos);
    }

    TEST_CASE_FIXTURE(Recorded, "of two as heavy, the one seen first is named") {
        rmp::app::detail::begin_frame_record(path);
        rmp::Texture held = held_texture("first.png", 16, 16);
        draw_at(1.0);
        held = held_texture("second.png", 16, 16);
        draw_at(1.016);
        CHECK(rmp::app::detail::end_frame_record());
        CHECK(written().find("\nlargest 16 16 1024 first.png\n") != std::string::npos);
    }

    TEST_CASE_FIXTURE(Recorded, "a line break in a name does not end its line") {
        rmp::app::detail::begin_frame_record(path);
        const rmp::Texture odd = held_texture("two\nlines\r.png", 4, 4);
        draw_at(1.0);
        draw_at(1.016);
        CHECK(rmp::app::detail::end_frame_record());
        CHECK(written().find("\nlargest 4 4 64 two lines .png\n") != std::string::npos);
    }

    TEST_CASE_FIXTURE(Recorded,
                      "with no provider a sample reads rlgl and the scene stack") {
        rmp::app::detail::set_frame_sample_provider({});
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0);
        draw_at(1.016);
        const auto kept = rmp::app::detail::recorded_samples();
        REQUIRE(kept.size() == 1);
        // The unit tests draw with raylib's software renderer, which has no
        // batch to count, and run no scene.
        CHECK(kept[0].draws == 0);
        CHECK(kept[0].vertices == 0);
        CHECK(kept[0].flushes == 0);
        CHECK(kept[0].objects == rmp::objects::detail::held_count());
        CHECK(kept[0].scenes == rmp::Scene::depth());
    }

    TEST_CASE_FIXTURE(Recorded, "with no file named nothing is noted or written") {
        rmp::app::detail::begin_frame_record({});
        draw_at(1.0);
        draw_at(1.016);
        CHECK(rmp::app::detail::recorded_frames().empty());
        CHECK(samples == 0); // and nobody is asked what a frame drew
        CHECK(rmp::app::detail::end_frame_record());
        CHECK_FALSE(std::filesystem::exists(path));
    }

    TEST_CASE_FIXTURE(Recorded, "a record begun again starts empty") {
        rmp::app::detail::begin_frame_record(path);
        draw_at(1.0);
        draw_at(1.016);
        rmp::app::detail::begin_frame_record(path);
        CHECK(rmp::app::detail::recorded_frames().empty());
        CHECK(rmp::app::detail::recorded_samples().empty());
    }

    TEST_CASE_FIXTURE(Recorded, "with nobody's clock the frames are timed by raylib's") {
        rmp::app::detail::set_clock_provider({}, {});
        const double before = GetTime();
        rmp::app::detail::begin_frame_record(path);
        rmp::app::detail::frame_drawn();
        rmp::app::detail::frame_drawn();
        const auto timed = rmp::app::detail::recorded_frames();
        if (before > 0) { // the headless platform's goes on with no window open
            REQUIRE(timed.size() == 1);
            CHECK(timed[0] > 0);
            CHECK(timed[0] <= static_cast<float>(GetTime() - before));
        } else { // and GLFW's stands at 0: no frame is timed by it
            CHECK(timed.empty());
        }
    }

    TEST_CASE_FIXTURE(Recorded,
                      "a file that cannot be written is said, and the run goes on") {
        rmp::app::detail::begin_frame_record(
            (std::filesystem::temp_directory_path() / "no-such-folder" / "frames.txt")
                .string());
        draw_at(1.0);
        draw_at(1.016);
        CHECK_FALSE(rmp::app::detail::end_frame_record());
        CHECK(rmp::app::detail::recorded_frames().empty());
    }
}

#if defined(RMP_TEST_HEAP_COUNTER)
// NOLINTNEXTLINE(custom-rmp-raw-pointer): the signature of a C function
extern "C" [[gnu::visibility("default"), gnu::used]] void rmp_heap_count(const int counting,
                                                                         std::uint64_t *numbers) {
    if (counter.listening) counter.asked.push_back(counting);
    std::ranges::copy(counter.numbers, numbers);
}
#endif
