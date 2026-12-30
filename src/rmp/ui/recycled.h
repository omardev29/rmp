#pragma once
// ---------------------------------------------------------------------------
// Private to src/rmp/ui/. The records a frame of the interface hands Clay.
//
// Clay keeps a pointer to each until the frame is drawn, so one stays where it
// was put while more are added; and a menu makes the same ones sixty times a
// second, so their memory is kept from one frame to the next instead of asked
// for again. A record that goes is made new at once, not when its place is
// used next: what it held -- a skin's texture -- is let go with it.
// ---------------------------------------------------------------------------

#include <rmp/config.h>

#include <cstddef>
#include <deque>

namespace rmp::ui::detail {

template <class T> class Recycled {
public:
    // One more, as new. Good until clear() or, for the last one, pop().
    T &add() RMP_LIFETIMEBOUND {
        if (_used == _all.size()) _all.emplace_back();
        ++_used;
        return _all[_used - 1];
    }
    [[nodiscard]] bool empty() const { return _used == 0; }
    [[nodiscard]] std::size_t size() const { return _used; }
    // The last one added: there has to be one.
    [[nodiscard]] T &last() RMP_LIFETIMEBOUND { return _all[_used - 1]; }
    [[nodiscard]] const T &at(std::size_t i) const RMP_LIFETIMEBOUND { return _all[i]; }

    void pop() {
        if (_used == 0) return;
        --_used;
        _all[_used] = T{};
    }
    void clear() {
        while (_used > 0) pop();
    }
    // And the memory too: the interface shuts down.
    void forget() {
        _all.clear();
        _used = 0;
    }

private:
    std::deque<T> _all; // never moves an element when it grows at its end
    std::size_t _used = 0;
};

} // namespace rmp::ui::detail
