#pragma once
// ---------------------------------------------------------------------------
// Private to src/rmp/. The frame's presses and releases, handed out one by one.
//
// rmp::input works out what changed between two samples of the devices
// (begin_frame(), input.cpp); the scene stack hands each change to whoever
// hears it (scenes::detail::update(), scene.cpp). The state stays the one
// truth: an event is a difference between two frames of it, so _input() and
// just_pressed() cannot disagree.
// ---------------------------------------------------------------------------

#include <cstddef>

#include <rmp/input.h>

namespace rmp::input::detail {

// The turn of one change. While it lives, what was down is what was down just
// before it; when it ends, the change has happened.
//
//     for (std::size_t i = 0; i < Delivery::count(); ++i) {
//         const Delivery turn(i);
//         if (!turn.kept()) scene._input(turn.event());
//     }
//
// Every one of the frame's, in order: skipping one leaves the next with the
// wrong past.
class Delivery {
public:
    static std::size_t count();

    explicit Delivery(std::size_t index);
    ~Delivery();
    Delivery(const Delivery &) = delete;
    Delivery &operator=(const Delivery &) = delete;

    // The interface keeps it: a press on a control or in a text field, and the
    // release of one it kept.
    [[nodiscard]] bool kept() const { return _kept; }
    [[nodiscard]] const Event &event() const RMP_LIFETIMEBOUND { return _event; }
    // consume() was called.
    [[nodiscard]] bool consumed() const { return _event.was_consumed(); }
    // The press of a key the interface navigates with: whoever hears it and
    // asks for none of them is not playing with them (scene.cpp, `heard`).
    [[nodiscard]] bool presses_ui_key() const;

private:
    std::size_t _index;
    Event _event;
    bool _kept = false;
};

// What raylib counted of a press that may be over already (our patches,
// thirdparty/raylib/PATCHES.md): whether the key went down since the last
// poll, and how many times the button has since the window opened. False and 0
// on iOS, whose raylib comes built and counts nothing.
bool key_went_down(int key);
unsigned int mouse_press_count(int button);

} // namespace rmp::input::detail
