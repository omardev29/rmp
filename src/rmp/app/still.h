#pragma once
// ---------------------------------------------------------------------------
// Private to src/rmp/. [window] redraw = "changed": which frames are drawn.
//
// A menu nobody touches draws the same picture sixty times a second. With this
// on, a frame whose picture is the one already on the screen is worked out --
// the scenes, _draw() and the interface run as ever -- and not sent to the GPU,
// and the window is not swapped. rlgl says what a picture is, by its number
// (rlBeginPicture(), a patch of ours); this class says what to do with it.
//
// Nothing the player does waits: whatever they touch is drawn in that frame.
// What changes by itself -- a cursor that blinks, a menu that starts to fade --
// is seen changed by a frame that was not drawn, and drawn in the next.
// ---------------------------------------------------------------------------

#include <raylib.h> // Vector2

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace rmp::app::detail {

class Still {
public:
    enum class Frame {
        DRAWN, // as always
        COUNTED, // as always, and its picture numbered
        SKIPPED, // numbered, and nothing drawn
    };

    // What this frame is. `touched`: the player did something, or the window
    // changed; `now` in seconds.
    Frame next(bool touched, double now) {
        const bool due = touched || now - _drawn >= LONGEST || now < _drawn;
        if (_still && !due) return Frame::SKIPPED;
        _drawn = now;
        if (_still || _looking > 0) return Frame::COUNTED;
        // Something moves. Numbering a picture costs, so it is asked now and then
        // whether it still does.
        if (++_busy < BUSY_FRAMES) return Frame::DRAWN;
        _busy = 0;
        _looking = LOOKS;
        return Frame::COUNTED;
    }

    // The number of the picture that frame was, when it has one.
    void counted(Frame frame, std::optional<std::uint64_t> picture) {
        const bool same = picture && picture == _picture;
        _picture = picture;
        if (frame == Frame::SKIPPED) {
            // Something changed, and is not on the screen: the next is drawn.
            if (same) return;
            _still = false;
            _looking = LOOKS;
            return;
        }
        _still = same;
        if (_looking > 0) --_looking;
    }

    [[nodiscard]] bool still() const { return _still; }

    // A picture is drawn again this often at least: a window uncovered on a
    // desktop that keeps no copy of it is not left blank.
    static constexpr double LONGEST = 0.5;
    static constexpr int BUSY_FRAMES = 15;
    // The first may only learn that something was set since the last one, and two
    // more have to be the same.
    static constexpr int LOOKS = 3;

private:
    std::optional<std::uint64_t> _picture;
    double _drawn = 0; // when the last one was
    int _busy = 0;
    int _looking = 0;
    bool _still = false;
};

// [window] redraw, which a test can change.
void set_redraw_changed(bool changed_only);
// Around everything a frame draws, inside BeginDrawing(): what the frame is, and
// what its picture was. DRAWN, always, with redraw = "always".
Still::Frame begin_picture();
void end_picture(Still::Frame frame);

// What the player did since the last frame, and whether it is anything, or the
// window has another size: drawn at once. What this misses is drawn one frame
// later.
struct Touch {
    Vector2 moved{}; // the pointer, or a finger
    float wheel = 0;
    std::size_t events = 0; // what was pressed and let go, on any device
    bool resized = false;
};
inline bool touched(const Touch &touch) {
    return touch.moved.x != 0 || touch.moved.y != 0 || touch.wheel != 0 ||
        touch.events > 0 || touch.resized;
}

// How long a skipped frame lasts, with [window] fps or 0: there is no screen's
// refresh to wait for.
inline double still_frame_seconds(int fps) {
    constexpr double SMOOTH = 1.0 / 60;
    return fps > 0 ? std::max(SMOOTH, 1.0 / fps) : SMOOTH;
}

} // namespace rmp::app::detail
