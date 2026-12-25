// Does IKOS see it? A program with one mistake of each kind it is there for, on the line that says
// so, and the same program without them (RMP_MISTAKES is 0). tools/prove_ikos.py asks both, before it
// believes anything of a proof: each mistake has to be found on its line and for what it is, and
// nothing where there is none. A new IKOS, an option that went, a kind that has another number, a
// domain that knows less: each would leave the proofs saying "safe", and this is what tells.
#include "prove.h"

#include <array>
#include <span>
#include <string_view>

namespace {

constexpr int ONE_MORE = RMP_MISTAKES;
constexpr bool NO_CHECK = RMP_MISTAKES != 0;

struct Place {
    int x;
    int y;
};
struct Vector {
    float x;
    float y;
};

// What a reader of a file is made of: three numbers nobody knows, and what one is to the others.
class Bytes {
public:
    explicit Bytes(std::span<const unsigned char> all) : _all(all) {}
    void skip(std::size_t count) {
        if (count > _all.size() - _at) return;
        _at += count;
    }
    int next() {
        if (_at >= _all.size() + ONE_MORE) return 0;
        return _all.data()[_at++]; // WRONG OF POLYHEDRA: an index past an end
    }

private:
    std::span<const unsigned char> _all;
    std::size_t _at = 0;
};

} // namespace

// An index nobody asked about, and one that was.
extern "C" void past_the_end() {
    int numbers[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const unsigned at = any<unsigned>();
    RMP_GIVEN(at < 8 + ONE_MORE);
    numbers[at] = 0; // WRONG: an index past an end
}

// The last round of a loop, and no other.
extern "C" void past_the_end_of_a_loop() {
    int numbers[64];
    for (int i = 0; i < 64 + ONE_MORE; ++i) numbers[i] = i; // WRONG: an index past an end
}

// A file of any size, read as often as anybody likes, each step where the one before it ended.
extern "C" void past_the_end_of_a_file() {
#if RMP_POLYHEDRA
    unsigned char bytes[4096];
    __ikos_abstract_mem(bytes, sizeof bytes);
    const std::size_t size = any<std::size_t>();
    RMP_GIVEN(size <= sizeof bytes);
    Bytes file(
        std::span<const unsigned char>(static_cast<const unsigned char *>(bytes), size));
    while (any<bool>()) {
        if (any<bool>()) {
            file.skip(any<std::size_t>());
        } else {
            file.next();
        }
    }
#endif
}

// The proofs' library refuses it before the memory does, which is a claim that is not so.
extern "C" void past_the_end_of_an_array() {
    std::array<int, 4> four{};
    const std::size_t at = any<std::size_t>();
    if (at < four.size() || NO_CHECK) four[at] = 1; // WRONG IN array: a claim
}

extern "C" void through_nothing() {
    Place here{ 1, 2 };
    Place *place = any<bool>() || !NO_CHECK ? &here : nullptr;
    place->x = 3; // WRONG: a null pointer followed
}

// Past a mistake there is no doubt of, IKOS follows nothing: each of these is alone.
int sink;
extern "C" void never_written() {
#if RMP_MISTAKES
    int value;
#else
    int value = 1;
#endif
    sink = value + 1; // WRONG: a variable with nothing in it
}
extern "C" void never_written_whole() {
    Place place;
    if (any<bool>() || !NO_CHECK) place.x = 1;
    const Place *there = &place;
    if (there->x == 1) sink = 1; // WRONG: a variable with nothing in it
}
// LLVM would have made these two right, one by its own choice and the other by taking it out, before
// IKOS looked (held() and PASSES in tools/prove_ikos.py).
extern "C" void written_on_one_path() {
    int value;
    if (any<bool>() || !NO_CHECK) value = 1;
    if (value == 1) sink = 1; // WRONG: a variable with nothing in it
}
extern "C" void a_float_written_on_one_path() {
    float value;
    if (any<bool>() || !NO_CHECK) value = 1;
    if (value > 0) sink = 1; // WRONG: a variable with nothing in it
}
extern "C" void a_pointer_nobody_set() {
    int here = 1;
    int *where;
    if (any<bool>() || !NO_CHECK) where = &here;
    *where = 2; // WRONG: a variable with nothing in it + a null pointer followed
}
extern "C" void a_read_nobody_uses() {
    int numbers[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const unsigned at = any_of(0U, 7U + ONE_MORE);
    const int read = numbers[at]; // WRONG: an index past an end
}

extern "C" void by_nothing() {
    const int parts = any_of(1 - ONE_MORE, 10);
    const int whole = any_of(0, 100);
    const int part = whole / parts; // WRONG: a division by zero
    RMP_GIVEN(part != 1000);
}

extern "C" void more_than_an_int_holds() {
    int sum = any_of(0, 2147483647 - 1 + ONE_MORE);
    sum = sum + 1; // WRONG: an overflow
    RMP_GIVEN(sum != 0);
}

extern "C" void less_than_an_int_holds() {
    int sum = any_of(-2147483647 - 1 + (1 - ONE_MORE), 0);
    sum = sum - 1; // WRONG: an underflow
    RMP_GIVEN(sum != 0);
}

extern "C" void a_shift_too_far() {
    const unsigned by = any_of(0U, 31U + ONE_MORE);
    const unsigned bits = 1U << by; // WRONG: a shift past the width
    RMP_GIVEN(bits != 3);
}

extern "C" void a_claim_that_is_not_so() {
    const int page = any_of(0, 10 + ONE_MORE);
    if (page > 10) __ikos_assert(0); // WRONG: a claim
}

// What it does of a function that is not here, it says: anything may have been written there.
extern "C" void somebody_elses(int **);
extern "C" void a_write_nobody_knows() {
    int here = 1;
    int *where = &here;
#if RMP_MISTAKES
    somebody_elses(&where); // WRONG: what a function with no code does
#endif
    RMP_GIVEN(where != nullptr);
}

// And what IKOS does not see, which tools/prove_ikos.py says that it does not.
struct Row {
    char letters[4];
    int after;
};
extern "C" void what_it_does_not_see() {
#if RMP_MISTAKES
    sink = static_cast<int>(any<float>()); // NOT SEEN: a number that an int does not hold
    Row row{};
    row.letters[any_of(0, 6)] = 1; // NOT SEEN: an index past an array, inside its struct
    Vector there;
    if (there.x > 0) sink = 1; // NOT SEEN: a float of a struct that nobody wrote
#endif
}

// What a float is, nobody knows, and no whole number of all there are is left out either.
extern "C" void any_is_any() {
#if RMP_MISTAKES
    const float real = any<float>();
    if (real != real) __ikos_assert(0); // WRONG: a claim
    if (real > 1e30f) __ikos_assert(0); // WRONG: a claim
    if (any<int>() == -2147483647 - 1) __ikos_assert(0); // WRONG: a claim
    if (any<unsigned>() == 4294967295U) __ikos_assert(0); // WRONG: a claim
    if (any<long long>() == 1LL << 40) __ikos_assert(0); // WRONG: a claim
    if (any<std::size_t>() == ~std::size_t{ 0 }) __ikos_assert(0); // WRONG: a claim
    if (any<short>() == -32768) __ikos_assert(0); // WRONG: a claim
    if (any<signed char>() == -128) __ikos_assert(0); // WRONG: a claim
    if (any<unsigned char>() == 255) __ikos_assert(0); // WRONG: a claim
    if (any<bool>()) __ikos_assert(0); // WRONG: a claim
    if (!any<bool>()) __ikos_assert(0); // WRONG: a claim
#endif
}

// The end of it, which is how a proof is known to have come to one: IKOS has to say of the claim
// after a loop that ends that it is false, and of one after a loop that does not that it is not
// there. (tools/prove_ikos.py asks this one apart: it has no mistake in it, and no end.)
extern "C" void with_no_end() {
    for (;;) {
        if (any<int>() == 7 && NO_CHECK) break;
    }
}
