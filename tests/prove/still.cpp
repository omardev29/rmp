// [window] redraw = "changed": which frames are drawn.
#include "prove.h"
#include "rmp/app/still.h"

using rmp::app::detail::Still;

// Whatever a game draws, however its pictures come and go, and whatever the player touches: the
// screen has this frame's picture or the last one's, never an older one, and this one's when the
// player did something.
// PROVES src/rmp/app/still.h: next, counted, still
// WITH UNWIND 8
// BREAKS src/rmp/app/still.h: `if (_still && !due) return Frame::SKIPPED;` -> `if (_still) return Frame::SKIPPED;`
// BREAKS src/rmp/app/still.h: `            _still = false;` -> `            ;`
// BREAKS src/rmp/app/still.h: `const bool same = picture && picture == _picture;` -> `const bool same = _picture.has_value();`
void prove_the_screen_is_one_frame_behind_at_most() {
    Still still;
    // Settled on a picture, which is on the screen.
    const auto first = any<std::uint64_t>();
    still.counted(Still::Frame::COUNTED, first);
    still.counted(Still::Frame::COUNTED, first);
    RMP_HOLDS(still.still(), "two the same are still");
    std::optional<std::uint64_t> screen = first;
    std::optional<std::uint64_t> before = first;
    double now = 0;
    for (int i = 0; i < 6; ++i) {
        std::optional<std::uint64_t> picture;
        if (any<bool>()) picture = any<std::uint64_t>();
        const bool touched = any<bool>();
        now += any<bool>() ? 0.016 : 1.0;
        const Still::Frame frame = still.next(touched, now);
        if (frame != Still::Frame::DRAWN) still.counted(frame, picture);
        if (frame != Still::Frame::SKIPPED) screen = picture;
        if (touched)
            RMP_HOLDS(frame != Still::Frame::SKIPPED, "what is touched is drawn");
        RMP_HOLDS(screen == picture || screen == before, "one frame behind at most");
        before = picture;
    }
}
