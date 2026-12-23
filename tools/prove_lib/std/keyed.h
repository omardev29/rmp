// The containers whose elements stay where they are: map, set, unordered_map, unordered_multimap,
// unordered_set and list. An element is put in a place of its own and `_order` says which comes
// first, so that a reference to one lives through what is added and erased around it, as in the
// real ones.
#pragma once
#include <functional>
#include "base.h"
#include "items.h"

namespace RMP_STD {

namespace rmp_model {

template <class T> class Places {
public:
    template <class V, class Of> class Iterator {
    public:
        using value_type = std::remove_cv_t<V>;
        using difference_type = std::ptrdiff_t;
        using reference = V &;
        constexpr Iterator() = default;
        constexpr Iterator(Of *of, std::size_t at) : _of(of), _at(at) {}
        template <class W, class Any>
        constexpr Iterator(const Iterator<W, Any> &other)
            : _of(other.of()), _at(other.at()) {}
        constexpr V &operator*() const { return _of->element(_at); }
        constexpr V *operator->() const { return &_of->element(_at); }
        constexpr Iterator &operator++() {
            RMP_STD_NEEDS(_at < _of->size(), "an iterator past the end");
            ++_at;
            return *this;
        }
        constexpr Iterator operator++(int) {
            const Iterator here = *this;
            ++*this;
            return here;
        }
        constexpr Iterator &operator--() {
            RMP_STD_NEEDS(_at > 0, "an iterator before the beginning");
            --_at;
            return *this;
        }
        constexpr Of *of() const { return _of; }
        constexpr std::size_t at() const { return _at; }
        template <class W, class Any>
        constexpr bool operator==(const Iterator<W, Any> &other) const {
            return _at == other.at();
        }

    private:
        Of *_of = nullptr;
        std::size_t _at = 0;
    };
    using value_type = T;
    using size_type = std::size_t;
    using iterator = Iterator<T, Places>;
    using const_iterator = Iterator<const T, const Places>;

    constexpr std::size_t size() const noexcept { return _size; }
    constexpr bool empty() const noexcept { return _size == 0; }
    constexpr iterator begin() noexcept { return iterator(this, 0); }
    constexpr iterator end() noexcept { return iterator(this, _size); }
    constexpr const_iterator begin() const noexcept { return const_iterator(this, 0); }
    constexpr const_iterator end() const noexcept { return const_iterator(this, _size); }

    constexpr T &element(std::size_t at) {
        RMP_STD_NEEDS(at < _size, "what an iterator past the end points at");
        return _items.v[_order[at]];
    }
    constexpr const T &element(std::size_t at) const {
        RMP_STD_NEEDS(at < _size, "what an iterator past the end points at");
        return _items.v[_order[at]];
    }
    constexpr void clear() noexcept {
        while (_size > 0) remove(_size - 1);
    }

protected:
    constexpr T &put(std::size_t at, T item) {
        RMP_STD_ROOM(_size < RMP_STD_ITEMS, "RMP_STD_ITEMS");
        if constexpr (!WHOLE) _items.room();
        std::size_t place = 0;
        while (_used[place]) ++place;
        _used[place] = true;
        _items.v[place] = std::move(item);
        for (std::size_t i = _size; i > at; --i) _order[i] = _order[i - 1];
        _order[at] = static_cast<unsigned char>(place);
        ++_size;
        return _items.v[place];
    }
    constexpr void remove(std::size_t at) {
        RMP_STD_NEEDS(at < _size, "erase() of the end");
        const std::size_t place = _order[at];
        if constexpr (!std::is_trivially_destructible_v<T>) _items.v[place] = T{};
        _used[place] = false;
        for (std::size_t i = at; i + 1 < _size; ++i) _order[i] = _order[i + 1];
        --_size;
    }

private:
    static constexpr bool WHOLE = requires { sizeof(T); };
    typename Held<T, WHOLE>::type _items{};
    bool _used[RMP_STD_ITEMS]{};
    unsigned char _order[RMP_STD_ITEMS]{};
    std::size_t _size = 0;
};

// `Sorted`: in the order of its keys. The unordered ones keep the order things came in, one of the
// orders the real ones may have.
template <class K, class V, class Less, bool Sorted, bool Many>
class Map : public Places<std::pair<K, V>> {
    using Base = Places<std::pair<K, V>>;

public:
    using key_type = K;
    using mapped_type = V;
    using iterator = typename Base::iterator;
    using const_iterator = typename Base::const_iterator;

    constexpr Map() = default;
    constexpr Map(std::initializer_list<std::pair<K, V>> items) {
        for (const auto &item : items) insert(item);
    }

    template <class Q> constexpr iterator find(const Q &key) {
        return iterator(this, place_of(key));
    }
    template <class Q> constexpr const_iterator find(const Q &key) const {
        return const_iterator(this, place_of(key));
    }
    template <class Q> constexpr bool contains(const Q &key) const {
        return place_of(key) < this->size();
    }
    template <class Q> constexpr std::size_t count(const Q &key) const {
        std::size_t found = 0;
        for (std::size_t i = 0; i < this->size(); ++i) {
            if (same(this->element(i).first, key)) ++found;
        }
        return found;
    }
    // The equal ones come one after another: put() keeps them so.
    template <class Q> constexpr std::pair<iterator, iterator> equal_range(const Q &key) {
        const std::size_t first = place_of(key);
        return { iterator(this, first), iterator(this, first + count(key)) };
    }
    constexpr V &operator[](const K &key) {
        const std::size_t at = place_of(key);
        return at < this->size() ? this->element(at).second : added(key, V{});
    }
    template <class Q> constexpr V &at(const Q &key) {
        const std::size_t at = place_of(key);
        RMP_STD_NEEDS(at < this->size(),
                      "map::at() of a missing key throws std::out_of_range");
        return this->element(at).second;
    }
    template <class Q> constexpr const V &at(const Q &key) const {
        const std::size_t at = place_of(key);
        RMP_STD_NEEDS(at < this->size(),
                      "map::at() of a missing key throws std::out_of_range");
        return this->element(at).second;
    }
    constexpr auto insert(std::pair<K, V> item) {
        return emplace(std::move(item.first), std::move(item.second));
    }
    template <class Q, class... A> constexpr auto emplace(Q &&key, A &&...args) {
        const std::size_t at = place_of(key);
        const bool fresh = Many || at >= this->size();
        if (fresh) added(K(std::forward<Q>(key)), V(std::forward<A>(args)...));
        if constexpr (Many) {
            return iterator(this, place_of(this->element(this->size() - 1).first));
        } else {
            return std::pair<iterator, bool>(iterator(this, fresh ? _last : at), fresh);
        }
    }
    template <class Q, class... A> constexpr auto try_emplace(Q &&key, A &&...args) {
        return emplace(std::forward<Q>(key), std::forward<A>(args)...);
    }
    template <class Q, class W> constexpr auto insert_or_assign(Q &&key, W &&value) {
        const std::size_t at = place_of(key);
        if (at < this->size()) {
            this->element(at).second = V(std::forward<W>(value));
            return std::pair<iterator, bool>(iterator(this, at), false);
        }
        added(K(std::forward<Q>(key)), V(std::forward<W>(value)));
        return std::pair<iterator, bool>(iterator(this, _last), true);
    }
    constexpr iterator erase(iterator at) {
        this->remove(at.at());
        return iterator(this, at.at());
    }
    constexpr iterator erase(const_iterator at) {
        this->remove(at.at());
        return iterator(this, at.at());
    }
    constexpr std::size_t erase(const K &key) {
        std::size_t gone = 0;
        for (std::size_t at = place_of(key); at < this->size(); at = place_of(key)) {
            this->remove(at);
            ++gone;
        }
        return gone;
    }

private:
    template <class A, class B> static constexpr bool same(const A &a, const B &b) {
        if constexpr (Sorted) {
            return !Less{}(a, b) && !Less{}(b, a);
        } else {
            return a == b;
        }
    }
    template <class Q> constexpr std::size_t place_of(const Q &key) const {
        for (std::size_t i = 0; i < this->size(); ++i) {
            if (same(this->element(i).first, key)) return i;
        }
        return this->size();
    }
    constexpr V &added(K key, V value) {
        std::size_t at = this->size();
        if constexpr (Sorted) {
            at = 0;
            while (at < this->size() && Less{}(this->element(at).first, key)) ++at;
        } else if constexpr (Many) {
            const std::size_t first = place_of(key);
            if (first < this->size()) at = first + count(key);
        }
        _last = at;
        return this->put(at, std::pair<K, V>(std::move(key), std::move(value))).second;
    }

    std::size_t _last = 0; // where the last one went
};

template <class K, class Less, bool Sorted> class Set : public Places<K> {
public:
    using key_type = K;
    using iterator = typename Places<K>::iterator;
    using const_iterator = typename Places<K>::const_iterator;

    constexpr Set() = default;
    constexpr Set(std::initializer_list<K> items) {
        for (const K &item : items) insert(item);
    }
    template <class Q> constexpr const_iterator find(const Q &key) const {
        return const_iterator(this, place_of(key));
    }
    template <class Q> constexpr bool contains(const Q &key) const {
        return place_of(key) < this->size();
    }
    template <class Q> constexpr std::size_t count(const Q &key) const {
        return contains(key);
    }
    constexpr std::pair<iterator, bool> insert(K item) {
        const std::size_t found = place_of(item);
        if (found < this->size()) return { iterator(this, found), false };
        std::size_t at = this->size();
        if constexpr (Sorted) {
            at = 0;
            while (at < this->size() && Less{}(this->element(at), item)) ++at;
        }
        this->put(at, std::move(item));
        return { iterator(this, at), true };
    }
    template <class... A> constexpr std::pair<iterator, bool> emplace(A &&...args) {
        return insert(K(std::forward<A>(args)...));
    }
    constexpr iterator erase(const_iterator at) {
        this->remove(at.at());
        return iterator(this, at.at());
    }
    constexpr std::size_t erase(const K &key) {
        const std::size_t at = place_of(key);
        if (at == this->size()) return 0;
        this->remove(at);
        return 1;
    }

private:
    template <class Q> constexpr std::size_t place_of(const Q &key) const {
        for (std::size_t i = 0; i < this->size(); ++i) {
            if constexpr (Sorted) {
                if (!Less{}(this->element(i), key) && !Less{}(key, this->element(i)))
                    return i;
            } else {
                if (this->element(i) == key) return i;
            }
        }
        return this->size();
    }
};

} // namespace rmp_model

} // namespace RMP_STD
