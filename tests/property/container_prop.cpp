// ---------------------------------------------------------------------------
// Properties of rmp::container: a FixedVector does what a std::vector does, and a
// FixedString what a std::string does, for any calls in any order, as long as what
// they hold fits; and of a text that does not, whole letters are kept. ESBMC proves the
// same of small ones (tests/prove/container.cpp): these are as large as a game's.
// ---------------------------------------------------------------------------

#include "check.h"
#include "gen.h"

#include "../../src/rmp/container/total.h"

#include <rmp/container.h>

#include <doctest.h>
#include <rapidcheck.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// covers: rmp::container::FixedString::FixedString [template]
// covers: rmp::container::FixedString::append_cut [template]
// covers: rmp::container::FixedString::assign_cut [template]
// covers: rmp::container::FixedString::capacity [template]
// covers: rmp::container::FixedString::clear [template]
// covers: rmp::container::FixedString::cut [template]
// covers: rmp::container::FixedString::empty [template]
// covers: rmp::container::FixedString::operator basic_string_view [template]
// covers: rmp::container::FixedString::size [template]
// covers: rmp::container::FixedString::try_append [template]
// covers: rmp::container::FixedString::try_assign [template]
// covers: rmp::container::FixedString::view [template]
// covers: rmp::container::FixedVector::FixedVector [template]
// covers: rmp::container::FixedVector::back [template]
// covers: rmp::container::FixedVector::begin [template]
// covers: rmp::container::FixedVector::capacity [template]
// covers: rmp::container::FixedVector::clear [template]
// covers: rmp::container::FixedVector::emplace_back [template]
// covers: rmp::container::FixedVector::empty [template]
// covers: rmp::container::FixedVector::end [template]
// covers: rmp::container::FixedVector::erase [template]
// covers: rmp::container::FixedVector::front [template]
// covers: rmp::container::FixedVector::full [template]
// covers: rmp::container::FixedVector::insert [template]
// covers: rmp::container::FixedVector::items [template]
// covers: rmp::container::FixedVector::operator[] [template]
// covers: rmp::container::FixedVector::pop_back [template]
// covers: rmp::container::FixedVector::push_back [template]
// covers: rmp::container::FixedVector::resize [template]
// covers: rmp::container::FixedVector::size [template]
// covers: rmp::container::FixedVector::try_push_back [template]
// covers: rmp::container::operator<=> [template]
// covers: rmp::container::operator== [template]

namespace {

using rmp::container::FixedString;
using rmp::container::FixedVector;

// One call of each of the two, the same.
template <class T, std::size_t N, class Make>
void one_call(FixedVector<T, N> &ours, std::vector<T> &theirs, const Make &make) {
    const T value = make();
    const auto at = static_cast<std::size_t>(
        *rc::gen::inRange(0, static_cast<int>(theirs.size()) + 1));
    switch (*rc::gen::inRange(0, 9)) {
        case 0:
        case 1:
        case 2: {
            const bool fits = theirs.size() < N;
            RC_ASSERT(ours.try_push_back(value) == fits);
            if (fits) theirs.push_back(value);
            break;
        }
        case 3:
            if (ours.full()) break;
            RC_ASSERT(ours.emplace_back(value) == value);
            ours.back() = value;
            theirs.push_back(value);
            break;
        case 4:
            if (theirs.empty()) break;
            ours.pop_back();
            theirs.pop_back();
            break;
        case 5:
            if (ours.full()) break;
            ours.insert(at, value);
            theirs.insert(theirs.begin() + static_cast<std::ptrdiff_t>(at), value);
            break;
        case 6:
            if (at == theirs.size()) break;
            ours.erase(at);
            theirs.erase(theirs.begin() + static_cast<std::ptrdiff_t>(at));
            break;
        case 7: {
            const auto count = *rc::gen::inRange<std::size_t>(0, N + 1);
            ours.resize(count);
            theirs.resize(count);
            break;
        }
        default:
            if (*rc::gen::inRange(0, 4) == 0) {
                ours.clear();
                theirs.clear();
            } else {
                // There and back, through a copy and a move.
                FixedVector<T, N> copy = ours;
                RC_ASSERT(copy == ours);
                ours = std::move(copy);
            }
    }
}

template <class T, std::size_t N>
void same(const FixedVector<T, N> &ours, const std::vector<T> &theirs) {
    RC_ASSERT(ours.size() == theirs.size());
    RC_ASSERT(ours.empty() == theirs.empty());
    RC_ASSERT(ours.full() == (theirs.size() == ours.capacity()));
    RC_ASSERT(std::equal(ours.begin(), ours.end(), theirs.begin(), theirs.end()));
    for (std::size_t i = 0; i < theirs.size(); ++i) RC_ASSERT(ours[i] == theirs[i]);
    FixedVector<T, N> again;
    for (const T &one : theirs) again.push_back(one);
    RC_ASSERT(again == ours);
    RC_ASSERT(std::ranges::equal(ours.items(), theirs));
    if (theirs.empty()) return;
    RC_ASSERT(ours.front() == theirs.front());
    RC_ASSERT(ours.back() == theirs.back());
}

// What src/rmp asks of one (src/rmp/container/total.h), against a std::vector asked the same.
template <class T, std::size_t N, class Make>
void one_total_call(FixedVector<T, N> &ours, std::vector<T> &theirs, const Make &make) {
    const auto at =
        static_cast<std::size_t>(*rc::gen::inRange(0, 2 * static_cast<int>(N)));
    switch (*rc::gen::inRange(0, 8)) {
        case 0:
        case 1:
        case 2: {
            const T value = make();
            const bool fits = theirs.size() < N;
            RC_ASSERT(ours.try_push_back(value) == fits);
            if (fits) theirs.push_back(value);
            break;
        }
        case 3: {
            const std::optional<T> taken = rmp::detail::take_last(ours);
            RC_ASSERT(taken.has_value() == !theirs.empty());
            if (taken) {
                RC_ASSERT(*taken == theirs.back());
                theirs.pop_back();
            }
            break;
        }
        case 4: {
            const T value = make();
            const bool there = rmp::detail::with_last(ours, [&](T &one) { one = value; });
            RC_ASSERT(there == !theirs.empty());
            if (there) theirs.back() = value;
            break;
        }
        case 5: {
            const std::optional<T> one = rmp::detail::at_of(ours, at);
            RC_ASSERT(one.has_value() == (at < theirs.size()));
            if (one) RC_ASSERT(*one == theirs[at]);
            break;
        }
        case 6: {
            const std::optional<T> one = rmp::detail::last_of(ours);
            RC_ASSERT(one.has_value() == !theirs.empty());
            if (one) RC_ASSERT(*one == theirs.back());
            break;
        }
        default: {
            const T pivot = make();
            const auto gone = [&pivot](const T &one) { return one < pivot; };
            rmp::detail::drop_if(ours, gone);
            std::erase_if(theirs, gone);
            break;
        }
    }
    RC_ASSERT(std::ranges::equal(ours, theirs));
}

} // namespace

TEST_SUITE("container: properties") {
    TEST_CASE("a FixedVector does what a std::vector does") {
        rmp::test::check("of numbers", [] {
            FixedVector<int, 20> ours;
            std::vector<int> theirs;
            const int calls = *rc::gen::inRange(0, 80);
            for (int i = 0; i < calls; ++i)
                one_call(ours, theirs, [] { return *rc::gen::arbitrary<int>(); });
            same(ours, theirs);
        });
        rmp::test::check("of texts, which have to be ended", [] {
            FixedVector<std::string, 9> ours;
            std::vector<std::string> theirs;
            const int calls = *rc::gen::inRange(0, 60);
            for (int i = 0; i < calls; ++i)
                one_call(ours, theirs, [] {
                    return std::string(*rc::gen::inRange<std::size_t>(0, 40), 'x');
                });
            same(ours, theirs);
        });
    }

    TEST_CASE(
        "what src/rmp asks of a FixedVector always has an answer, and the right one") {
        rmp::test::check("asked of one of numbers", [] {
            FixedVector<int, 7> ours;
            std::vector<int> theirs;
            const int calls = *rc::gen::inRange(0, 90);
            for (int i = 0; i < calls; ++i)
                one_total_call(ours, theirs, [] { return *rc::gen::inRange(-5, 6); });
        });
        rmp::test::check("asked of one of texts", [] {
            FixedVector<std::string, 5> ours;
            std::vector<std::string> theirs;
            const int calls = *rc::gen::inRange(0, 60);
            for (int i = 0; i < calls; ++i)
                one_total_call(ours, theirs, [] {
                    return std::string(*rc::gen::inRange<std::size_t>(0, 40), 'x');
                });
        });
        rmp::test::check("asked of one with room for one", [] {
            FixedVector<int, 1> ours;
            std::vector<int> theirs;
            const int calls = *rc::gen::inRange(0, 30);
            for (int i = 0; i < calls; ++i)
                one_total_call(ours, theirs, [] { return *rc::gen::inRange(0, 3); });
        });
    }

    TEST_CASE("a FixedString does what a std::string does, while it fits") {
        rmp::test::check("in any order", [] {
            FixedString<24> ours;
            std::string theirs;
            const int calls = *rc::gen::inRange(0, 20);
            for (int i = 0; i < calls; ++i) {
                const std::string more = *rmp::test::gen::hostile_string();
                switch (*rc::gen::inRange(0, 5)) {
                    case 0: {
                        const bool fits = theirs.size() + more.size() <= 24;
                        RC_ASSERT(ours.try_append(more) == fits);
                        if (fits) theirs += more;
                        break;
                    }
                    case 1: {
                        const bool fits = more.size() <= 24;
                        RC_ASSERT(ours.try_assign(more) == fits);
                        if (fits) theirs = more;
                        break;
                    }
                    case 2: {
                        const bool whole = ours.append_cut(more);
                        RC_ASSERT(whole == (theirs.size() + more.size() <= 24));
                        RC_ASSERT(
                            std::string_view(theirs + more).starts_with(ours.view()));
                        RC_ASSERT(ours.size() >= theirs.size());
                        theirs = ours.view();
                        break;
                    }
                    case 3: {
                        const bool whole = ours.assign_cut(more);
                        RC_ASSERT(whole == (more.size() <= 24));
                        RC_ASSERT(ours == FixedString<24>::cut(more));
                        // No more is lost than the rest of a letter.
                        RC_ASSERT(whole || ours.size() >= 21);
                        theirs = ours.view();
                        break;
                    }
                    default:
                        ours.clear();
                        theirs.clear();
                }
                RC_ASSERT(ours.view() == theirs);
                RC_ASSERT(ours.size() == theirs.size());
                RC_ASSERT(ours.empty() == theirs.empty());
                RC_ASSERT(ours.size() <= ours.capacity());
                // NOLINTNEXTLINE(readability-simplify-subscript-expr): one past its end
                RC_ASSERT(ours.view().data()[ours.size()] == '\0');
                // In the order of their texts.
                const FixedString<24> other = FixedString<24>::cut(more);
                RC_ASSERT((ours < other) == (theirs < std::string(other.view())));
                RC_ASSERT((ours == other) == (theirs == std::string(other.view())));
            }
        });
    }
}
