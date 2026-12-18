#pragma once

// ExpiringMap<K, V>: a map whose entries disappear at their own deadline.
//
// For "remember this for a while": dial cooldowns, recently seen peers, rate-limited addresses,
// deduplication of recent items. insert_or_assign() gives each entry an expiry time; find() and
// contains() treat an expired entry as absent at the time passed in, and expire(now) removes the
// expired entries, cheapest first, so a periodic call (or a timer armed at next_expiry()) keeps
// memory bounded by what is live.
//
// A HashMap holds the entries; a min-heap of (deadline, key) orders them by expiry. Changing an
// entry's deadline leaves its old heap item behind, recognized as stale and dropped when it
// surfaces; the heap is rebuilt when stale items outnumber live entries, so it stays O(size()).
// The heap keeps a copy of each key, so K must be copyable.
//
// The map takes time as arguments and never reads a clock: pass steady_clock::now(), a test
// clock's time, or a loop's cached time. size() counts entries not yet removed by expire() or
// erase(), expired or not. Not thread-safe.

#include <degitx/core/hash.hpp>
#include <degitx/core/hash_map.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace degitx {

template <class K, class V, class Time = std::chrono::steady_clock::time_point,
          class Hasher = Hash<K>, class KeyEqual = std::equal_to<>>
class ExpiringMap {
    static_assert(std::is_copy_constructible_v<K>,
                  "ExpiringMap keeps a copy of each key in its heap: K must be copyable");

public:
    using key_type = K;
    using mapped_type = V;
    using time_point = Time;
    using size_type = std::size_t;

    ExpiringMap() = default;

    // Sets the value of `key` and its expiry time; returns the stored value.
    template <class K2, class V2>
    V& insert_or_assign(K2&& key, V2&& value, Time expires_at) {
        if (Entry* entry = entries_.get(key)) {
            entry->value = std::forward<V2>(value);
            if (entry->expires_at != expires_at) {
                entry->expires_at = expires_at;
                push(K(key), expires_at);
            }
            return entry->value;
        }
        const auto [it, inserted] = entries_.try_emplace(
            K(std::forward<K2>(key)), Entry{V(std::forward<V2>(value)), expires_at});
        push(it->first, expires_at);
        return it->second.value;
    }

    // The value of `key` if it is present and not expired at `now` (expires_at > now).
    template <class K2>
    [[nodiscard]] V* find(const K2& key, Time now) {
        Entry* entry = entries_.get(key);
        return entry != nullptr && now < entry->expires_at ? &entry->value : nullptr;
    }
    template <class K2>
    [[nodiscard]] const V* find(const K2& key, Time now) const {
        const Entry* entry = entries_.get(key);
        return entry != nullptr && now < entry->expires_at ? &entry->value : nullptr;
    }
    template <class K2>
    [[nodiscard]] bool contains(const K2& key, Time now) const {
        return find(key, now) != nullptr;
    }

    // The expiry time of `key`, expired or not, until it is removed.
    template <class K2>
    [[nodiscard]] std::optional<Time> expiry(const K2& key) const {
        const Entry* entry = entries_.get(key);
        return entry != nullptr ? std::optional<Time>(entry->expires_at) : std::nullopt;
    }

    // Removes `key`; false if it was absent.
    template <class K2>
    bool erase(const K2& key) {
        return entries_.erase(key) != 0;
    }

    // Removes every entry with expires_at <= now; returns how many.
    size_type expire(Time now) {
        return expire(now, [](const K& /*key*/, const V& /*value*/) {});
    }
    // As expire(now), handing each removed entry to on_expired(K&&, V&&) first.
    template <class Fn>
    size_type expire(Time now, Fn on_expired) {
        size_type removed = 0;
        while (!heap_.empty() && !(now < heap_.front().expires_at)) {
            HeapItem item = pop(); // NOLINT(misc-const-correctness): its key moves out below
            auto it = entries_.find(item.key);
            if (it == entries_.end() || it->second.expires_at != item.expires_at) {
                continue; // stale: the entry was erased or got another deadline
            }
            V value = std::move(it->second.value);
            entries_.erase(it);
            ++removed;
            on_expired(std::move(item.key), std::move(value));
        }
        return removed;
    }

    // The earliest expiry time of the entries, if any (to arm a timer); drops stale heap items
    // on the way.
    [[nodiscard]] std::optional<Time> next_expiry() {
        while (!heap_.empty()) {
            const HeapItem& top = heap_.front();
            const Entry* entry = entries_.get(top.key);
            if (entry != nullptr && entry->expires_at == top.expires_at) {
                return top.expires_at;
            }
            pop();
        }
        return std::nullopt;
    }

    [[nodiscard]] size_type size() const noexcept { return entries_.size(); }
    [[nodiscard]] bool empty() const noexcept { return entries_.empty(); }

    void clear() noexcept {
        entries_.clear();
        heap_.clear();
    }

    // Calls fn(const K&, V&, Time expires_at) for every entry not yet removed, in no particular
    // order. fn must not modify the map.
    template <class Fn>
    void for_each(Fn fn) {
        for (auto& [key, entry] : entries_) {
            fn(key, entry.value, entry.expires_at);
        }
    }

private:
    struct Entry {
        V value;
        Time expires_at;
    };
    struct HeapItem {
        Time expires_at;
        K key;
    };
    // std::*_heap build a max-heap: "greater deadline is lower priority" makes it a min-heap.
    struct Later {
        bool operator()(const HeapItem& a, const HeapItem& b) const {
            return b.expires_at < a.expires_at;
        }
    };

    void push(K key, Time expires_at) {
        heap_.push_back(HeapItem{expires_at, std::move(key)});
        std::push_heap(heap_.begin(), heap_.end(), Later{});
        if (heap_.size() > 2 * entries_.size() + 16) {
            rebuild_heap();
        }
    }

    HeapItem pop() {
        std::pop_heap(heap_.begin(), heap_.end(), Later{});
        HeapItem item = std::move(heap_.back());
        heap_.pop_back();
        return item;
    }

    // Replaces the heap with one item per live entry.
    void rebuild_heap() {
        std::vector<HeapItem> fresh;
        fresh.reserve(entries_.size());
        for (const auto& [key, entry] : entries_) {
            fresh.push_back(HeapItem{entry.expires_at, key});
        }
        std::make_heap(fresh.begin(), fresh.end(), Later{});
        heap_ = std::move(fresh);
    }

    HashMap<K, Entry, Hasher, KeyEqual> entries_;
    std::vector<HeapItem> heap_;
};

} // namespace degitx
