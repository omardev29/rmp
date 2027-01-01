// rmp::container: what is in a FixedVector is what was put in it, whatever is put, taken out and
// moved and in what order; each thing in it is made once and ended once; and a FixedString is never
// written past its room, nor cut in the middle of a letter.
#include "prove.h"
#include "rmp/container/container.cpp"

using rmp::container::FixedString;
using rmp::container::FixedVector;
using rmp::container::detail::whole_letters;

namespace {

// How many there are, and a mark of its own on each, so that one ended twice, or read where
// nothing was made, is seen.
int alive = 0;
constexpr int MADE = 0x600D;
struct Counted {
    int value = 0;
    int mark = MADE;
    Counted() { ++alive; }
    explicit Counted(int v) : value(v) { ++alive; }
    Counted(const Counted &other) : value(other.value) {
        RMP_HOLDS(other.mark == MADE, "what is copied is there");
        ++alive;
    }
    Counted(Counted &&other) noexcept : value(other.value) {
        RMP_HOLDS(other.mark == MADE, "what is moved is there");
        ++alive;
    }
    Counted &operator=(const Counted &other) {
        RMP_HOLDS(mark == MADE && other.mark == MADE, "both are there");
        value = other.value;
        return *this;
    }
    Counted &operator=(Counted &&other) noexcept {
        RMP_HOLDS(mark == MADE && other.mark == MADE, "both are there");
        value = other.value;
        return *this;
    }
    ~Counted() {
        RMP_HOLDS(mark == MADE, "what is ended is there");
        mark = 0;
        --alive;
    }
};

// What a vector of three does, written as plainly as can be.
struct Plain {
    int values[3] = {};
    std::size_t size = 0;
};

int value_of(const Counted &one) { return one.value; }
int value_of(const int &one) { return one; }

// One thing done to both, and the two say the same.
template <class T> void do_one(FixedVector<T, 3> &real, Plain &plain) {
    const int value = any<int>();
    const auto at = any_of<std::size_t>(0, 3);
    switch (any_of(0, 5)) {
        case 0: {
            const bool put = real.try_push_back(T(value));
            RMP_HOLDS(put == (plain.size < 3), "one goes in while there is room");
            if (put) plain.values[plain.size++] = value;
            break;
        }
        case 1:
            if (plain.size == 0) break;
            real.pop_back();
            --plain.size;
            break;
        case 2:
            if (plain.size == 3 || at > plain.size) break;
            real.insert(at, T(value));
            for (std::size_t i = plain.size; i > at; --i)
                plain.values[i] = plain.values[i - 1];
            plain.values[at] = value;
            ++plain.size;
            break;
        case 3:
            if (at >= plain.size) break;
            real.erase(at);
            for (std::size_t i = at; i + 1 < plain.size; ++i)
                plain.values[i] = plain.values[i + 1];
            --plain.size;
            break;
        case 4:
            real.resize(at);
            for (std::size_t i = plain.size; i < at; ++i) plain.values[i] = 0;
            plain.size = at;
            break;
        default:
            real.clear();
            plain.size = 0;
    }
}

template <class T> void same(const FixedVector<T, 3> &real, const Plain &plain) {
    RMP_HOLDS(real.size() == plain.size, "as many");
    RMP_HOLDS(real.empty() == (plain.size == 0) && real.full() == (plain.size == 3),
              "and it says so");
    for (std::size_t i = 0; i < plain.size; ++i)
        RMP_HOLDS(value_of(real[i]) == plain.values[i], "and the same ones");
}

} // namespace

// PROVES include/rmp/container.h: size, empty, full, try_push_back, pop_back, insert, erase, resize, clear, make, shrink, emplace_back, push_back
// PROVES src/rmp/container/container.cpp: stop_full, stop_outside
// WITH ITEMS 4 UNWIND 6
// BREAKS include/rmp/container.h: `        if (full()) return false;\n        make(std::move(one));` -> `        make(std::move(one));`
// BREAKS include/rmp/container.h: `i > index; --i)` -> `i > index + 1; --i)`
// BREAKS include/rmp/container.h: `i + 1 < _room.used; ++i)` -> `i + 2 < _room.used; ++i)`
// BREAKS include/rmp/container.h: `if (count < _room.used) shrink(count);` -> ``
void prove_a_vector_of_numbers_holds_what_was_put_in_it() {
    FixedVector<int, 3> real;
    Plain plain;
    for (int i = 0; i < 3; ++i) do_one(real, plain);
    same(real, plain);
}

// PROVES include/rmp/container.h: end_from, take
// WITH ITEMS 4 UNWIND 6
// BREAKS include/rmp/container.h: `            std::destroy_at(std::addressof(places.all[used]));` -> `            ;`
// BREAKS include/rmp/container.h: `        other.end_from(0);` -> `        other.used = 0;`
// BREAKS include/rmp/container.h: `        end_from(0);\n        take(other);` -> `        take(other);`
void prove_each_thing_in_it_is_made_once_and_ended_once() {
    alive = 0;
    {
        FixedVector<Counted, 3> real;
        Plain plain;
        for (int i = 0; i < 2; ++i) do_one(real, plain);
        same(real, plain);
        RMP_HOLDS(alive == static_cast<int>(plain.size), "one for each that is in it");
        FixedVector<Counted, 3> other;
        if (any<bool>()) (void)other.try_push_back(Counted(7));
        if (any<bool>()) {
            other = real;
            same(real, plain);
        } else {
            other = std::move(real);
            RMP_HOLDS(real.empty(), "what was moved from has nothing");
        }
        same(other, plain);
        FixedVector<Counted, 3> third(other);
        same(third, plain);
        FixedVector<Counted, 3> fourth(std::move(third));
        same(fourth, plain);
    }
    RMP_HOLDS(alive == 0, "and none is left behind");
}

// PROVES src/rmp/container/container.cpp: whole_letters
// WITH TEXT 8 ITEMS 2 UNWIND 10
// BREAKS src/rmp/container/container.cpp: `back <= room; ++back)` -> `true; ++back)`
// BREAKS src/rmp/container/container.cpp: `if (text.size() <= room) return text.size();` -> ``
// BREAKS src/rmp/container/container.cpp: `!= 0x80U) return room - back;` -> `!= 0x80U) return room;`
void prove_a_text_is_cut_between_two_letters() {
    char bytes[8];
    any_bytes(bytes);
    const std::string_view text(bytes, any_of<std::size_t>(0, 8));
    const auto room = any<std::size_t>();
    const std::size_t whole = whole_letters(text, room);
    RMP_HOLDS(whole <= room && whole <= text.size(), "it fits, and it is of the text");
    if (text.size() <= room)
        RMP_HOLDS(whole == text.size(), "all of it when all of it fits");
    // Of a text whose letters are four bytes at most, which is UTF-8, no letter is cut.
    const auto goes_on = [&](std::size_t at) {
        return (static_cast<unsigned char>(bytes[at]) & 0xC0U) == 0x80U;
    };
    if (whole < text.size() && whole >= 3)
        RMP_HOLDS(!goes_on(whole) ||
                      (goes_on(whole - 1) && goes_on(whole - 2) && goes_on(whole - 3)),
                  "the next byte starts a letter");
}

// PROVES include/rmp/container.h: put, try_assign, try_append, append_cut, assign_cut, view, cut
// WITH TEXT 6 ITEMS 2 UNWIND 8
// BREAKS include/rmp/container.h: `if (text.size() > N - _size) return false;` -> `if (text.size() > N) return false;`
// BREAKS include/rmp/container.h: `if (text.size() > N) return false;` -> ``
// BREAKS include/rmp/container.h: `whole_letters(text, N - _size);` -> `whole_letters(text, N);`
void prove_a_string_never_leaves_its_room() {
    char bytes[6];
    any_bytes(bytes);
    FixedString<5> text = "ab";
    for (int i = 0; i < 3; ++i) {
        // Of somebody else's text, or of its own.
        const auto length = any_of<std::size_t>(0, 6);
        const std::string_view more =
            any<bool>() ? std::string_view(bytes, length) : text.view().substr(0, length);
        const std::size_t had = text.size();
        const std::size_t many = more.size();
        switch (any_of(0, 3)) {
            case 0: {
                const bool put = text.try_append(more);
                RMP_HOLDS(put == (many <= 5 - had), "all of it, when it fits");
                RMP_HOLDS(text.size() == (put ? had + many : had), "or nothing");
                break;
            }
            case 1: {
                const bool put = text.try_assign(more);
                RMP_HOLDS(text.size() == (put ? many : had),
                          "in place of what there was");
                break;
            }
            case 2:
                RMP_HOLDS(text.append_cut(more) == (many <= 5 - had),
                          "it says when it cut");
                break;
            default:
                RMP_HOLDS(text.assign_cut(more) == (many <= 5), "and so does the other");
        }
        RMP_HOLDS(text.size() <= 5, "it is never longer than its room");
        RMP_HOLDS(text.view().data()[text.size()] == '\0', "and it ends in a NUL");
    }
}
