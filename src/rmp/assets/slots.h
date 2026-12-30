#pragma once
// ===========================================================================
// Private to src/rmp/. Things kept in numbered places, and keys to them.
//
// THE ONE PLACE WHERE "IS IT STILL THERE?" IS ANSWERED. An rmp::Handle to an
// object and an rmp::Texture are the same two numbers, a SlotKey: which place,
// and the how-manieth thing that was put in it. A key is a value -- nothing to
// dangle -- and what it leads to is asked for here every time. The number goes
// up when the thing goes, so a key to it finds nothing from then on, whoever
// is in its place.
//
// AND A PLACE WHOSE NUMBER HAS RUN OUT IS NEVER USED AGAIN. It went round: one
// reused a thousand times a second gets there in seven weeks, and a key kept
// since then led to something else. It costs an empty cell for the rest of the
// run.
//
// Proved, not only tested: tests/prove/slots.cpp plays every order of these
// calls, with a place about to run out, against what each key should find.
// ===========================================================================

#include <rmp/assets.h> // rmp::detail::SlotKey
#include <rmp/config.h>

#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

namespace rmp::detail {

template <class T> class Slots {
public:
    // A place for something new, its value a T{}, and the key to it.
    SlotKey take() {
        unsigned index = 0;
        if (_free.empty()) {
            index = static_cast<unsigned>(_cells.size());
            _cells.emplace_back();
        } else {
            index = _free.back();
            _free.pop_back();
        }
        _cells[index].state = State::TAKEN;
        return SlotKey{ index, _cells[index].generation };
    }

    // Whether something is in that place, and whether it is the one the key is to.
    [[nodiscard]] bool taken(unsigned index) const {
        return index < _cells.size() && _cells[index].state == State::TAKEN;
    }
    [[nodiscard]] bool holds(SlotKey key) const {
        return taken(key.index) && _cells[key.index].generation == key.generation;
    }

    // What is in a place that is there: below size().
    [[nodiscard]] T &at(unsigned index) RMP_LIFETIMEBOUND { return _cells[index].value; }
    [[nodiscard]] const T &at(unsigned index) const RMP_LIFETIMEBOUND {
        return _cells[index].value;
    }

    // It goes: no key finds it any more. What was there is handed back, so that
    // its destructor, which may be the game's code and come back in here, runs
    // once the place is empty.
    [[nodiscard]] T drop(unsigned index) {
        if (!taken(index)) return T{};
        Cell &cell = _cells[index];
        if (cell.generation == LAST) {
            cell.state = State::SPENT;
        } else {
            ++cell.generation;
            cell.state = State::DROPPED;
        }
        return std::exchange(cell.value, T{});
    }
    // And its place may be taken again, when whoever dropped it says so.
    void give_back(unsigned index) {
        if (index >= _cells.size() || _cells[index].state != State::DROPPED) return;
        _cells[index].state = State::FREE;
        _free.push_back(index);
    }

    [[nodiscard]] unsigned size() const { return static_cast<unsigned>(_cells.size()); }
    void clear() {
        _cells.clear();
        _free.clear();
    }
    // For tests: how near its end the place is, and the key it has now.
    SlotKey set_generation(unsigned index, unsigned generation) {
        if (index >= _cells.size() || generation == 0) return {};
        _cells[index].generation = generation;
        return SlotKey{ index, generation };
    }

private:
    static constexpr unsigned LAST = std::numeric_limits<unsigned>::max();
    enum class State : unsigned char { FREE, TAKEN, DROPPED, SPENT };
    struct Cell {
        T value{};
        unsigned generation = 1; // never 0: the key of nothing is { 0, 0 }
        State state = State::FREE;
    };
    std::vector<Cell> _cells;
    std::vector<unsigned> _free;
};

} // namespace rmp::detail
