// ===========================================================================
// tools/prove_lib/std/, the C++ library the proofs run on (tools/prove.py), held to the real one:
// the same random calls on both, and the same answers.
//
// A proof is about the framework's code over that library, so a find() that is wrong there is a
// proof of something else. RMP_STD puts it in a namespace of its own here, beside std.
// ===========================================================================

#include "doctest.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <list>
#include <map>
#include <new>
#include <optional>
#include <queue>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
// What the library was asked for that it has no right to give: the claim that fails a proof.
int refused = 0;
} // namespace

// NOLINTBEGIN(cppcoreguidelines-macro-usage): the library's own switches, read by its #ifndef
#define RMP_STD_REFUSE(what) static_cast<void>(++refused)
#define RMP_STD model
#define RMP_STD_TEXT 64
#define RMP_STD_ITEMS 32
// NOLINTEND(cppcoreguidelines-macro-usage)
#include "../tools/prove_lib/ikos/array"
#include "../tools/prove_lib/ikos/tuple"
#include "../tools/prove_lib/std/algorithm"
#include "../tools/prove_lib/std/deque"
#include "../tools/prove_lib/std/list"
#include "../tools/prove_lib/std/map"
#include "../tools/prove_lib/std/optional"
#include "../tools/prove_lib/std/set"
#include "../tools/prove_lib/std/span"
#include "../tools/prove_lib/std/string"
#include "../tools/prove_lib/std/string_view"
#include "../tools/prove_lib/std/unordered_map"
#include "../tools/prove_lib/std/vector"

namespace {

// The same names twice: a Program below is written once and runs over each.
struct Real {
    using String = std::string;
    using StringView = std::string_view;
    template <class T, std::size_t N> using Array = std::array<T, N>;
    template <class... T> using Tuple = std::tuple<T...>;
    template <class T> using Vector = std::vector<T>;
    template <class T> using Deque = std::deque<T>;
    template <class T> using List = std::list<T>;
    template <class T> using Optional = std::optional<T>;
    template <class T> using Span = std::span<T>;
    template <class K, class V> using Map = std::map<K, V>;
    template <class K, class V> using UnorderedMap = std::unordered_map<K, V>;
    template <class K> using Set = std::set<K>;
    template <class V, class W> static void sort(V &v, W less) {
        std::sort(v.begin(), v.end(), less);
    }
    template <class V, class W> static void stable_sort(V &v, W less) {
        std::stable_sort(v.begin(), v.end(), less);
    }
    template <class V, class W> static void remove(V &v, W gone) {
        const auto rest = std::ranges::remove_if(v, gone);
        v.erase(rest.begin(), rest.end());
    }
    template <class V> static void unique(V &v) {
        const auto rest = std::ranges::unique(v);
        v.erase(rest.begin(), rest.end());
    }
    template <class V> static void reverse(V &v) { std::ranges::reverse(v); }
    template <class V, class W> static bool equal(const V &v, const W &w) {
        return std::ranges::equal(v, w);
    }
    template <class V, class T> static auto lower(V &v, const T &x) {
        return std::ranges::lower_bound(v, x) - v.begin();
    }
    template <class V, class T> static auto upper(V &v, const T &x) {
        return std::ranges::upper_bound(v, x) - v.begin();
    }
    template <class V, class T> static auto find(V &v, const T &x) {
        return std::ranges::find(v, x) - v.begin();
    }
    template <class V> static auto smallest(V &v) {
        return std::ranges::min_element(v) - v.begin();
    }
    template <class V> static auto biggest(V &v) {
        return std::ranges::max_element(v) - v.begin();
    }
    template <class V, class W> static auto count(V &v, W wanted) {
        return std::ranges::count_if(v, wanted);
    }
    template <class V, class W> static void push_heap(V &v, W less) {
        std::ranges::push_heap(v, less);
    }
    template <class V, class W> static void pop_heap(V &v, W less) {
        std::ranges::pop_heap(v, less);
    }
};
struct Model {
    using String = model::string;
    using StringView = model::string_view;
    template <class T, std::size_t N> using Array = model::array<T, N>;
    template <class... T> using Tuple = model::tuple<T...>;
    template <class T> using Vector = model::vector<T>;
    template <class T> using Deque = model::deque<T>;
    template <class T> using List = model::list<T>;
    template <class T> using Optional = model::optional<T>;
    template <class T> using Span = model::span<T>;
    template <class K, class V> using Map = model::map<K, V>;
    template <class K, class V> using UnorderedMap = model::unordered_map<K, V>;
    template <class K> using Set = model::set<K>;
    template <class V, class W> static void sort(V &v, W less) {
        model::sort(v.begin(), v.end(), less);
    }
    template <class V, class W> static void stable_sort(V &v, W less) {
        model::stable_sort(v.begin(), v.end(), less);
    }
    template <class V, class W> static void remove(V &v, W gone) {
        const auto rest = model::ranges::remove_if(v, gone);
        v.erase(rest.begin(), rest.end());
    }
    template <class V> static void unique(V &v) {
        const auto rest = model::ranges::unique(v);
        v.erase(rest.begin(), rest.end());
    }
    template <class V> static void reverse(V &v) { model::ranges::reverse(v); }
    template <class V, class W> static bool equal(const V &v, const W &w) {
        return model::ranges::equal(v, w);
    }
    template <class V, class T> static auto lower(V &v, const T &x) {
        return model::ranges::lower_bound(v, x) - v.begin();
    }
    template <class V, class T> static auto upper(V &v, const T &x) {
        return model::ranges::upper_bound(v, x) - v.begin();
    }
    template <class V, class T> static auto find(V &v, const T &x) {
        return model::ranges::find(v, x) - v.begin();
    }
    template <class V> static auto smallest(V &v) {
        return model::ranges::min_element(v) - v.begin();
    }
    template <class V> static auto biggest(V &v) {
        return model::ranges::max_element(v) - v.begin();
    }
    template <class V, class W> static auto count(V &v, W wanted) {
        return model::ranges::count_if(v, wanted);
    }
    template <class V, class W> static void push_heap(V &v, W less) {
        model::ranges::push_heap(v, less);
    }
    template <class V, class W> static void pop_heap(V &v, W less) {
        model::ranges::pop_heap(v, less);
    }
};

// What a program answered, call after call.
struct Said {
    std::vector<std::int64_t> all;
    template <class T> void operator()(const T &n) {
        all.push_back(static_cast<std::int64_t>(n));
    }
    template <class S> void text(const S &s) {
        (*this)(s.size());
        for (const char c : s) (*this)(c);
    }
    template <class V> void items(const V &v) {
        (*this)(v.size());
        for (const auto &x : v) (*this)(x);
    }
};

struct Dice {
    std::mt19937 bits;
    int operator()(int most) { // 0 to most
        return static_cast<int>(bits() % static_cast<unsigned>(most + 1));
    }
    // A few letters of three, so that what is looked for is often there.
    std::string word(int most) {
        std::string w;
        for (int n = (*this)(most); n > 0; --n) w += static_cast<char>('a' + (*this)(2));
        return w;
    }
};

template <class L> void text_program(Dice dice, Said &said) {
    typename L::String s;
    const auto at = [&] {
        return static_cast<std::size_t>(dice(static_cast<int>(s.size())));
    };
    const auto count = [&] {
        return dice(4) == 0 ? std::string::npos : static_cast<std::size_t>(dice(6));
    };
    for (int step = 0; step < 40; ++step) {
        const std::string kept = dice.word(4);
        const typename L::StringView word(kept.data(), kept.size());
        const char letter = static_cast<char>('a' + dice(3));
        if (s.size() > 40) s.erase(10);
        switch (dice(13)) {
            case 0:
                s += word;
                break;
            case 1:
                s.push_back(letter);
                break;
            case 2:
                if (!s.empty()) s.pop_back();
                break;
            case 3:
                s.insert(at(), word);
                break;
            case 4:
                s.insert(at(), static_cast<std::size_t>(dice(3)), letter);
                break;
            case 5: {
                const std::size_t from = at();
                s.erase(from, count());
                break;
            }
            case 6: {
                const std::size_t from = at();
                s.replace(from, static_cast<std::size_t>(dice(3)), word);
                break;
            }
            case 7:
                s.resize(static_cast<std::size_t>(dice(12)), letter);
                break;
            case 8:
                s.append(static_cast<std::size_t>(dice(3)), letter);
                break;
            case 9:
                s.assign(word);
                break;
            case 10: {
                const std::size_t from = at();
                said.text(s.substr(from, count()));
                break;
            }
            case 11: {
                typename L::String other(word);
                s.swap(other);
                said.text(other);
                break;
            }
            case 12: {
                typename L::String copy = s;
                copy += letter;
                s = std::move(copy);
                break;
            }
            default:
                s.clear();
                break;
        }
        said.text(s);
        said(s.c_str()[s.size()]);
        std::array<char, 4> letters{};
        said(word.copy(letters.data(), letters.size(),
                       static_cast<std::size_t>(dice(static_cast<int>(word.size())))));
        for (const char each : letters) said(each);
        const std::size_t from = dice(3) == 0 ? std::string::npos : at();
        said(s.find(word, from));
        said(s.find(letter, from));
        said(s.rfind(word, from));
        said(s.rfind(letter, from));
        said(s.find_first_of(word, from));
        said(s.find_first_not_of(word, from));
        said(s.find_last_of(word, from));
        said(s.find_last_not_of(word, from));
        said(s.find_first_not_of(letter, from));
        said(s.find_last_not_of(letter, from));
        said(s.starts_with(word));
        said(s.ends_with(word));
        said(s.starts_with(letter));
        said(s.ends_with(letter));
        const typename L::String other(word);
        const int way = s.compare(word);
        said((way > 0) - (way < 0));
        said(s == other);
        said(s < other);
        said(s >= word);
        typename L::StringView view = s;
        view.remove_prefix(at());
        view.remove_suffix(static_cast<std::size_t>(dice(static_cast<int>(view.size()))));
        said.text(view);
        said(view.find(word));
        said(view.rfind(letter));
        said(view == word);
        said(view < word);
    }
}

// What has to be made and thrown away once each: a copy that is forgotten, or thrown twice.
struct Counted {
    int n = 0;
    static inline int alive = 0;
    Counted() { ++alive; }
    explicit Counted(int from) : n(from) { ++alive; }
    Counted(const Counted &other) : n(other.n) { ++alive; }
    Counted(Counted &&other) noexcept : n(other.n) { ++alive; }
    Counted &operator=(const Counted &) = default;
    Counted &operator=(Counted &&) noexcept = default;
    ~Counted() { --alive; }
    explicit operator std::int64_t() const { return n; }
    friend bool operator==(const Counted &a, const Counted &b) { return a.n == b.n; }
    friend auto operator<=>(const Counted &a, const Counted &b) { return a.n <=> b.n; }
};

template <class L, class T> void items_program(Dice dice, Said &said) {
    typename L::template Vector<T> v;
    const auto at = [&] { return dice(static_cast<int>(v.size())); };
    for (int step = 0; step < 40; ++step) {
        const T x(dice(6));
        if (v.size() > 20) v.resize(5, x);
        switch (dice(13)) {
            case 0:
                v.push_back(x);
                break;
            case 1:
                v.emplace_back(dice(6));
                break;
            case 2:
                if (!v.empty()) v.pop_back();
                break;
            case 3:
                v.insert(v.begin() + at(), x);
                break;
            case 4:
                if (!v.empty()) v.erase(v.begin() + dice(static_cast<int>(v.size()) - 1));
                break;
            case 5: {
                const int first = at();
                const int last = first + dice(static_cast<int>(v.size()) - first);
                v.erase(v.begin() + first, v.begin() + last);
                break;
            }
            case 6:
                v.resize(static_cast<std::size_t>(dice(9)), x);
                break;
            case 7:
                v.assign(static_cast<std::size_t>(dice(5)), x);
                break;
            case 8:
                L::sort(v, std::less<>{});
                break;
            case 9:
                L::stable_sort(v, [](const T &a, const T &b) {
                    return static_cast<std::int64_t>(a) / 2 <
                        static_cast<std::int64_t>(b) / 2;
                });
                break;
            case 10:
                L::remove(v, [&x](const T &y) { return y == x; });
                break;
            case 11:
                L::unique(v);
                break;
            case 12:
                L::reverse(v);
                break;
            default: {
                typename L::template Vector<T> other = v;
                said(L::equal(v, other));
                other.push_back(x);
                said(L::equal(v, other));
                said(L::equal(other, v));
                if (v.size() > 1) other[dice(2)] = x;
                other.pop_back();
                said(L::equal(v, other));
                other.push_back(x);
                v.swap(other);
                said(v == other);
                break;
            }
        }
        said.items(v);
        said(L::find(v, x));
        said(L::smallest(v));
        said(L::biggest(v));
        typename L::template Vector<T> sorted = v;
        L::sort(sorted, std::less<>{});
        said(L::lower(sorted, x));
        said(L::upper(sorted, x));
        const typename L::template Span<const T> all(v.data(), v.size());
        const auto cut = static_cast<std::size_t>(at());
        said.items(all.first(cut));
        said.items(all.subspan(cut));
        said.items(all.last(cut));
    }
}

template <class L> void keyed_program(Dice dice, Said &said) {
    typename L::template Map<int, int> sorted;
    typename L::template UnorderedMap<int, int> hashed;
    typename L::template Set<int> keys;
    for (int step = 0; step < 60; ++step) {
        const int key = dice(9);
        const int value = dice(99);
        switch (dice(6)) {
            case 0:
                sorted[key] = value, hashed[key] = value;
                break;
            case 1:
                said(sorted.try_emplace(key, value).second);
                said(hashed.try_emplace(key, value).second);
                break;
            case 2:
                said(sorted.insert_or_assign(key, value).second);
                said(hashed.insert_or_assign(key, value).second);
                break;
            case 3:
                said(sorted.erase(key));
                said(hashed.erase(key));
                break;
            case 4:
                said(keys.insert(key).second);
                break;
            case 5:
                said(keys.erase(key));
                break;
            default:
                if (const auto found = sorted.find(key); found != sorted.end())
                    sorted.erase(found);
                if (const auto found = hashed.find(key); found != hashed.end())
                    hashed.erase(found);
                break;
        }
        said(sorted.size());
        for (const auto &[k, x] : sorted) said(k), said(x);
        said(hashed.size());
        for (int k = 0; k <= 9; ++k) {
            const auto found = hashed.find(k);
            said(found == hashed.end() ? -1 : found->second);
            said(sorted.contains(k));
            said(sorted.count(k));
        }
        said(keys.size());
        for (const int k : keys) said(k);
        said(keys.contains(key));
    }
}

// What a size known when it compiles is kept in: IKOS's own two (tools/prove_lib/ikos/).
template <class L> void fixed_program(Dice dice, Said &said) {
    typename L::template Array<int, 6> all{};
    const typename L::template Array<int, 0> none{};
    said(none.size() + (none.empty() ? 1 : 0) + (none.begin() == none.end() ? 1 : 0));
    for (int step = 0; step < 40; ++step) {
        const auto at = static_cast<std::size_t>(dice(5));
        switch (dice(3)) {
            case 0:
                all[at] = dice(9);
                break;
            case 1:
                all.at(at) += 1;
                break;
            case 2:
                all.data()[at] = all.front() + all.back();
                break;
            default:
                if (dice(9) == 0) all.fill(dice(9));
                break;
        }
        const auto was = all;
        for (int &x : all) x = (x + 1) % 100;
        said(was == all);
        for (const int x : was) said(x);
        said(was.size() + static_cast<std::size_t>(was.cend() - was.cbegin()));
        typename L::template Tuple<int, char, std::int64_t> three(
            all[at], 'x', std::int64_t{ 1 } << 40);
        get<0>(three) += dice(9);
        said(get<0>(three)), said(get<1>(three)), said(get<2>(three));
    }
}

template <class L, class T> void queues_program(Dice dice, Said &said) {
    typename L::template Deque<T> both;
    typename L::template List<T> list;
    typename L::template Optional<T> maybe;
    for (int step = 0; step < 40; ++step) {
        const T x(dice(9));
        switch (dice(6)) {
            case 0:
            case 1:
                if (both.size() < 20) both.push_back(x), list.push_back(x);
                break;
            case 2:
                if (both.size() < 20) both.push_front(x), list.push_front(x);
                break;
            case 3:
                if (!both.empty()) both.pop_front(), list.pop_front();
                break;
            case 4:
                if (!both.empty()) both.pop_back(), list.pop_back();
                break;
            case 5:
                if (maybe) {
                    maybe.reset();
                } else {
                    maybe = x;
                }
                break;
            default:
                maybe.emplace(dice(9));
                break;
        }
        said(both.size());
        for (std::size_t i = 0; i < both.size(); ++i) said(both[i]);
        said(list.size());
        for (const T &y : list) said(y);
        if (!both.empty())
            said(both.front()), said(both.back()), said(list.front()), said(list.back());
        const typename L::template Optional<T> kept = maybe;
        said(kept.has_value());
        said(kept.value_or(x));
        said(kept == maybe);
    }
}

// What comes out of a heap, and when: the largest there is. How it is laid out inside is each
// library's own, and not asked.
template <class L, class T> void heap_program(Dice dice, Said &said) {
    typename L::template Vector<T> heap;
    for (int step = 0; step < 80; ++step) {
        if (heap.empty() || (heap.size() < 24 && dice(4) > 1)) {
            heap.push_back(static_cast<T>(dice(12)));
            L::push_heap(heap, std::less<>{});
        } else {
            L::pop_heap(heap, std::less<>{});
            said(heap.back());
            heap.pop_back();
        }
        if (!heap.empty()) said(heap.front());
        said(L::count(heap,
                      [](const T &x) { return static_cast<std::int64_t>(x) % 3 == 0; }));
    }
}

template <class Program> void on_both(Program program) {
    refused = 0;
    for (unsigned seed = 0; seed < 300; ++seed) {
        CAPTURE(seed);
        Said real;
        Said ours;
        program(Real{}, Dice{ std::mt19937(seed) }, real);
        program(Model{}, Dice{ std::mt19937(seed) }, ours);
        REQUIRE(real.all == ours.all);
    }
    CHECK(refused == 0);
    CHECK(Counted::alive == 0);
}

} // namespace

TEST_SUITE("prove: the library the proofs run on") {
    TEST_CASE("a string and a string_view answer as the real ones") {
        on_both([]<class L>(L, Dice dice, Said &said) { text_program<L>(dice, said); });
    }
    TEST_CASE("a vector, a span and the algorithms over them") {
        on_both(
            []<class L>(L, Dice dice, Said &said) { items_program<L, int>(dice, said); });
    }
    TEST_CASE("a vector of what has to be made and thrown away once each") {
        on_both([]<class L>(L, Dice dice, Said &said) {
            items_program<L, Counted>(dice, said);
        });
    }
    TEST_CASE("a heap gives the largest there is, and a count counts") {
        on_both(
            []<class L>(L, Dice dice, Said &said) { heap_program<L, int>(dice, said); });
        on_both([]<class L>(L, Dice dice, Said &said) {
            heap_program<L, Counted>(dice, said);
        });
    }
    TEST_CASE("a map, a hash table and a set") {
        on_both([]<class L>(L, Dice dice, Said &said) { keyed_program<L>(dice, said); });
    }
    TEST_CASE("an array and a tuple") {
        on_both([]<class L>(L, Dice dice, Said &said) { fixed_program<L>(dice, said); });
        static_assert(model::tuple_size<model::array<int, 6>>::value == 6);
        static_assert(model::tuple_size<model::tuple<int, char>>::value == 2);
        static_assert(
            std::is_same_v<model::tuple_element<1, model::tuple<int, char>>::type, char>);
        CHECK(model::array{ 1, 2, 3 } == model::to_array({ 1, 2, 3 }));
        CHECK(get<1>(model::make_tuple(1, 'b')) == 'b');
    }
    TEST_CASE("a deque, a list and an optional") {
        on_both([]<class L>(L, Dice dice, Said &said) {
            queues_program<L, int>(dice, said);
        });
        on_both([]<class L>(L, Dice dice, Said &said) {
            queues_program<L, Counted>(dice, said);
        });
    }

    // What a proof fails on. Said, and gone on from: here each of these stays inside the
    // model's own array, and the sanitizers of this program hear the ones that do not.
    TEST_CASE("what the caller may not ask for is refused") {
        const auto refuses = [](auto ask) {
            refused = 0;
            ask();
            const int n = refused;
            refused = 0;
            return n > 0;
        };
        model::vector<int> v{ 1, 2, 3 };
        const model::string s("abc");
        const model::optional<int> none;
        const model::array<int, 3> three{ 1, 2, 3 };
        const model::array<int, 0> nothing{};
        int sum = 0;
        CHECK_FALSE(refuses([&] { sum += three[2]; }));
        CHECK(
            refuses([&] { sum += nothing[0]; })); // its one place is there, and nobody's
        CHECK_FALSE(refuses([&] { sum += v[2]; }));
        CHECK(refuses([&] { sum += v[3]; }));
        CHECK(refuses([&] { v.erase(v.begin() + 3); }));
        CHECK_FALSE(refuses([&] { sum += s[2]; }));
        CHECK(refuses([&] { sum += s[4]; }));
        CHECK(refuses([&] { sum += s.at(3); }));
        CHECK(refuses([&] { sum += *none; }));
        CHECK(refuses([&] { model::vector<int>{}.pop_back(); }));
        CHECK(sum != 0);
    }
}
