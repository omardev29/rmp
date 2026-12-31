// [window] redraw = "changed": which frames are drawn (src/rmp/app/still.h). That
// a skipped one draws nothing, and what a picture's number sees, is asked of a
// real GPU in tests/ui_render_test.cpp.

#include "doctest.h"

#include "../src/rmp/app/still.h"

#include <cstdint>
#include <optional>

namespace {

using rmp::app::detail::Still;
using Frame = Still::Frame;

// The loop, and a game whose picture is `picture` in each frame.
struct Loop {
    Still still;
    double now = 0;
    int drawn = 0;
    int skipped = 0;
    std::optional<std::uint64_t> on_screen;

    Frame step(std::optional<std::uint64_t> picture, bool touched = false) {
        now += 1.0 / 60;
        const Frame frame = still.next(touched, now);
        if (frame != Frame::DRAWN) still.counted(frame, picture);
        if (frame == Frame::SKIPPED) {
            ++skipped;
        } else {
            ++drawn;
            on_screen = picture;
        }
        return frame;
    }
    void settle(std::uint64_t picture) {
        for (int i = 0; i < 3 * Still::BUSY_FRAMES && !still.still(); ++i) step(picture);
        REQUIRE(still.still());
        drawn = 0;
        skipped = 0;
    }
};

} // namespace

TEST_SUITE_BEGIN("app: still frames");

TEST_CASE("a picture that stays is drawn twice a second, and no more") {
    Loop loop;
    loop.settle(7);
    for (int i = 0; i < 600; ++i) loop.step(7); // ten seconds
    CHECK(loop.drawn >= 18);
    CHECK(loop.drawn <= 21);
    CHECK(loop.drawn + loop.skipped == 600);
}

TEST_CASE("one that moves is always drawn, and numbered in a few frames of each many") {
    Loop loop;
    int counted = 0;
    for (std::uint64_t i = 0; i < 180; ++i) {
        const Frame frame = loop.step(i);
        CHECK(frame != Frame::SKIPPED);
        if (frame == Frame::COUNTED) ++counted;
    }
    CHECK(counted > 0);
    CHECK(counted <= 180 / 4);
}

TEST_CASE("one nobody can number is always drawn") {
    Loop loop;
    for (int i = 0; i < 180; ++i) CHECK(loop.step(std::nullopt) != Frame::SKIPPED);
    // And two of those are not the same picture.
    CHECK_FALSE(loop.still.still());
}

TEST_CASE("what the player touches is drawn in that frame") {
    Loop loop;
    loop.settle(7);
    loop.step(7);
    CHECK(loop.step(8, true) == Frame::COUNTED);
    CHECK(loop.on_screen == 8);
    // Touched, and nothing came of it: still at once.
    loop.settle(8);
    CHECK(loop.step(8, true) == Frame::COUNTED);
    CHECK(loop.step(8) == Frame::SKIPPED);
}

TEST_CASE("what changes by itself is on the screen one frame later") {
    Loop loop;
    loop.settle(7);
    loop.step(7);
    CHECK(loop.step(8) == Frame::SKIPPED); // seen
    CHECK(loop.step(8) == Frame::COUNTED); // and drawn
    CHECK(loop.on_screen == 8);
    CHECK(loop.step(8) == Frame::SKIPPED); // and that was all
}

TEST_CASE(
    "however a game's pictures come and go, the screen is one frame behind at most") {
    // Every pattern of two pictures and an unknown one, eight frames long.
    for (int pattern = 0; pattern < 6561; ++pattern) {
        Loop loop;
        loop.settle(1);
        std::optional<std::uint64_t> before = 1;
        int left = pattern;
        for (int i = 0; i < 8; ++i, left /= 3) {
            const std::optional<std::uint64_t> now =
                left % 3 == 0 ? std::nullopt : std::optional<std::uint64_t>(left % 3);
            loop.step(now);
            const bool right = loop.on_screen == now || loop.on_screen == before;
            if (!right) {
                CAPTURE(pattern);
                CAPTURE(i);
                REQUIRE(right);
            }
            before = now;
        }
    }
}

TEST_CASE("a clock that goes back draws, and does not wait for it") {
    Loop loop;
    loop.settle(7);
    loop.now = -100;
    CHECK(loop.step(7) == Frame::COUNTED);
    CHECK(loop.step(7) == Frame::SKIPPED);
}

TEST_CASE("[window] redraw = \"always\" numbers nothing, and is what a game has") {
    for (int i = 0; i < 40; ++i) {
        const Frame frame = rmp::app::detail::begin_picture();
        CHECK(frame == Frame::DRAWN);
        rmp::app::detail::end_picture(frame);
    }
}

TEST_CASE("with \"changed\" and no window there is no picture to number") {
    rmp::app::detail::set_redraw_changed(true);
    for (int i = 0; i < 40; ++i) {
        const Frame frame = rmp::app::detail::begin_picture();
        CHECK(frame == Frame::DRAWN);
        rmp::app::detail::end_picture(frame);
    }
    rmp::app::detail::set_redraw_changed(false);
}

TEST_CASE("a skipped frame lasts a frame of the game, and 1/60 s at least") {
    using rmp::app::detail::still_frame_seconds;
    CHECK(still_frame_seconds(0) == doctest::Approx(1.0 / 60));
    CHECK(still_frame_seconds(30) == doctest::Approx(1.0 / 30));
    CHECK(still_frame_seconds(240) == doctest::Approx(1.0 / 60));
}

TEST_CASE("each thing the player does is a touch, and nothing at all is none") {
    using rmp::app::detail::Touch;
    using rmp::app::detail::touched;
    CHECK_FALSE(touched({}));
    CHECK(touched({ .moved = { 1, 0 } }));
    CHECK(touched({ .moved = { 0, -1 } }));
    CHECK(touched({ .wheel = -1 }));
    CHECK(touched({ .events = 1 }));
    CHECK(touched({ .resized = true }));
}

TEST_SUITE_END();
