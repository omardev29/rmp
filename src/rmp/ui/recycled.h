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

#include "../invariant.h"

#include <rmp/config.h>

#include <cstddef>
#include <memory>
#include <vector>

namespace rmp::ui::detail {

template <class T> class Recycled {
public:
    // One more, as new. Good until clear() or, for the last one, pop().
    T &add() RMP_LIFETIMEBOUND {
        if (_used == _all.size()) _all.push_back(std::make_unique<T>());
        ++_used;
        return *_all[_used - 1];
    }
    [[nodiscard]] bool empty() const { return _used == 0; }
    [[nodiscard]] std::size_t size() const { return _used; }
    // The last one added: there has to be one.
    [[nodiscard]] T &last() RMP_LIFETIMEBOUND {
        RMP_INVARIANT(_used > 0, "the last of some");
        return *_all[_used - 1];
    }
    [[nodiscard]] const T &at(std::size_t i) const RMP_LIFETIMEBOUND {
        RMP_INVARIANT(i < _used, "one that is in use, and not one that was");
        return *_all[i];
    }

    void pop() {
        if (_used == 0) return;
        --_used;
        *_all[_used] = T{};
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
    // Each where it was made, whatever the list does as it grows. Not a deque,
    // which asks for memory as soon as there is one, menu or no menu.
    std::vector<std::unique_ptr<T>> _all;
    std::size_t _used = 0;
};

} // namespace rmp::ui::detail
