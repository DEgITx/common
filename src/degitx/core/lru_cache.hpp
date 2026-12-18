#pragma once

// LruCache<K, V>: a map of at most `capacity` entries that evicts the least recently used one.
//
// For bounded memoization: resolved names, parsed documents, peer records, responses. get()
// and put() make an entry the most recently used; when put() adds an entry to a full cache, the
// least recently used entry goes. peek() looks without touching the order.
//
// Entries sit in one vector, linked by indices into a recency list (no node allocation per
// entry), and a HashMap from key to index finds them. Both grow as the cache fills and keep
// their memory after that. The key is stored twice (in the entry and in the index), so K must
// be copyable; prefer small keys or keys that share their data.
//
// To learn what is evicted (to close a connection, flush a record), call pop_lru() yourself
// before put() when size() == capacity(). Not thread-safe.

#include <degitx/core/assert.hpp>
#include <degitx/core/hash.hpp>
#include <degitx/core/hash_map.hpp>
#include <degitx/core/scope_exit.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace degitx {

template <class K, class V, class Hasher = Hash<K>, class KeyEqual = std::equal_to<>>
class LruCache {
    static_assert(std::is_copy_constructible_v<K>,
                  "LruCache keys are stored twice: K must be copyable");

public:
    using key_type = K;
    using mapped_type = V;
    using size_type = std::size_t;

    // `capacity` >= 1 (checked).
    explicit LruCache(size_type capacity) : capacity_(capacity) {
        DEGITX_CHECK_MSG(capacity >= 1 && capacity < kNone, "LruCache: capacity {} out of range",
                         capacity);
    }

    [[nodiscard]] size_type size() const noexcept { return entries_.size(); }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }
    [[nodiscard]] size_type capacity() const noexcept { return capacity_; }

    // Changes the capacity, evicting the least recently used entries that no longer fit.
    void set_capacity(size_type capacity) {
        DEGITX_CHECK_MSG(capacity >= 1 && capacity < kNone, "LruCache: capacity {} out of range",
                         capacity);
        capacity_ = capacity;
        while (entries_.size() > capacity_) {
            unlink_and_erase(tail_);
        }
    }

    // The value of `key`, made the most recently used; null if absent.
    template <class K2>
    [[nodiscard]] V* get(const K2& key) {
        const std::uint32_t* found = index_.get(key);
        if (found == nullptr) {
            return nullptr;
        }
        move_to_front(*found);
        return &entries_[*found].value;
    }

    // The value of `key` without changing the order; null if absent.
    template <class K2>
    [[nodiscard]] const V* peek(const K2& key) const {
        const std::uint32_t* found = index_.get(key);
        return found != nullptr ? &entries_[*found].value : nullptr;
    }

    template <class K2>
    [[nodiscard]] bool contains(const K2& key) const {
        return index_.contains(key);
    }

    // Sets the value of `key` (inserting it, or assigning to the present one) and makes it the
    // most recently used; a full cache evicts its least recently used entry first. Returns the
    // stored value.
    template <class K2, class V2>
    V& put(K2&& key, V2&& value) {
        if (std::uint32_t* found = index_.get(key)) {
            entries_[*found].value = std::forward<V2>(value);
            move_to_front(*found);
            return entries_[*found].value;
        }
        const auto index = static_cast<std::uint32_t>(entries_.size());
        entries_.push_back(
            Entry{K(std::forward<K2>(key)), V(std::forward<V2>(value)), kNone, kNone});
        auto undo = ScopeExit{[this]() noexcept { entries_.pop_back(); }};
        index_.try_emplace(entries_.back().key, index);
        undo.release();
        link_front(index);
        if (entries_.size() > capacity_) {
            unlink_and_erase(tail_); // never the new entry, which is at the front
        }
        return entries_[head_].value;
    }

    // Removes `key`; false if it was absent.
    template <class K2>
    bool erase(const K2& key) {
        const std::uint32_t* found = index_.get(key);
        if (found == nullptr) {
            return false;
        }
        unlink_and_erase(*found);
        return true;
    }

    // Removes and returns the least recently used entry; nullopt if the cache is empty.
    std::optional<std::pair<K, V>> pop_lru() {
        if (entries_.empty()) {
            return std::nullopt;
        }
        Entry& lru = entries_[tail_];
        std::optional<std::pair<K, V>> result(std::in_place, std::move(lru.key),
                                              std::move(lru.value));
        // The moved-from key must not be used to find the index entry: erase it by position.
        unlink_and_erase_moved(tail_, result->first);
        return result;
    }

    // The least and the most recently used keys; the cache must not be empty.
    [[nodiscard]] const K& lru_key() const noexcept {
        DEGITX_ASSERT(!empty());
        return entries_[tail_].key;
    }
    [[nodiscard]] const K& mru_key() const noexcept {
        DEGITX_ASSERT(!empty());
        return entries_[head_].key;
    }

    // Calls fn(const K&, V&) for every entry, most recently used first. fn must not modify
    // the cache.
    template <class Fn>
    void for_each(Fn fn) {
        for (std::uint32_t i = head_; i != kNone; i = entries_[i].next) {
            fn(std::as_const(entries_[i].key), entries_[i].value);
        }
    }
    template <class Fn>
    void for_each(Fn fn) const {
        for (std::uint32_t i = head_; i != kNone; i = entries_[i].next) {
            fn(entries_[i].key, entries_[i].value);
        }
    }

    void clear() noexcept {
        entries_.clear();
        index_.clear();
        head_ = kNone;
        tail_ = kNone;
    }

private:
    static constexpr std::uint32_t kNone = (std::numeric_limits<std::uint32_t>::max)();

    struct Entry {
        K key;
        V value;
        std::uint32_t prev; // towards the most recently used
        std::uint32_t next; // towards the least recently used
    };

    void link_front(std::uint32_t i) noexcept {
        entries_[i].prev = kNone;
        entries_[i].next = head_;
        if (head_ != kNone) {
            entries_[head_].prev = i;
        }
        head_ = i;
        if (tail_ == kNone) {
            tail_ = i;
        }
    }

    void unlink(std::uint32_t i) noexcept {
        const Entry& entry = entries_[i];
        (entry.prev != kNone ? entries_[entry.prev].next : head_) = entry.next;
        (entry.next != kNone ? entries_[entry.next].prev : tail_) = entry.prev;
    }

    void move_to_front(std::uint32_t i) noexcept {
        if (head_ != i) {
            unlink(i);
            link_front(i);
        }
    }

    void unlink_and_erase(std::uint32_t i) {
        index_.erase(entries_[i].key);
        unlink(i);
        fill_hole(i);
    }

    // As unlink_and_erase(), for an entry whose key has been moved out into `key`.
    void unlink_and_erase_moved(std::uint32_t i, const K& key) {
        index_.erase(key);
        unlink(i);
        fill_hole(i);
    }

    // Moves the last entry into the unlinked slot `i`, keeping the vector without holes.
    void fill_hole(std::uint32_t i) {
        const auto last = static_cast<std::uint32_t>(entries_.size() - 1);
        if (i != last) {
            entries_[i] = std::move(entries_[last]);
            const Entry& moved = entries_[i];
            (moved.prev != kNone ? entries_[moved.prev].next : head_) = i;
            (moved.next != kNone ? entries_[moved.next].prev : tail_) = i;
            *index_.get(moved.key) = i;
        }
        entries_.pop_back();
    }

    std::vector<Entry> entries_;
    HashMap<K, std::uint32_t, Hasher, KeyEqual> index_;
    std::uint32_t head_ = kNone; // most recently used
    std::uint32_t tail_ = kNone; // least recently used
    size_type capacity_;
};

} // namespace degitx
