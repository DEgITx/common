#pragma once

// SlotMap<T>: objects addressed by keys that notice when their object is gone.
//
// A key is a slot index plus the slot's generation, 8 bytes. Erasing an object bumps the
// generation of its slot, so the old key stops matching even after the slot is reused: get()
// returns null instead of someone else's object. That is the difference from a pointer or a bare
// index, which silently start to mean the new occupant. For tables of things that die while
// others still hold references to them: connections, timers, pending requests, GPU resources.
//
//   SlotMap<Connection> connections;
//   const auto key = connections.emplace(socket);      // hand the key out, not a pointer
//   ...
//   if (Connection* c = connections.get(key)) { ... }  // null once the connection was erased
//
// Insert, erase and lookup are O(1); objects are not moved on erase. Growth moves the objects
// to a bigger block (keys stay valid, pointers and references do not), with the strong
// exception guarantee. Iteration visits the live objects in slot order and skips the free
// slots. A key fits into a uint64 (to_bits / from_bits) for C APIs and user data fields.
//
// Each map type has its own key type (SlotMap<T>::Key is SlotKey<T> by default, or name a tag),
// so keys of different maps do not mix. A slot whose 32-bit generation would wrap is retired
// instead of reused, so a stale key can never match again. Using a stale key with operator[]
// is a checked failure; get() and contains() are the way to ask. Not thread-safe.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/uninitialized.hpp>
#include <degitx/core/hash.hpp>
#include <degitx/core/scope_exit.hpp>

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace degitx {

template <class T, class Tag>
class SlotMap;

namespace detail {
template <class Map, bool Const>
class SlotMapIterator;
struct SlotMapTestAccess; // defined by the tests only
} // namespace detail

// The key of an object in a SlotMap. The default key is null and matches nothing.
template <class Tag>
class SlotKey {
public:
    constexpr SlotKey() noexcept = default;

    [[nodiscard]] constexpr std::uint32_t index() const noexcept { return index_; }
    [[nodiscard]] constexpr std::uint32_t generation() const noexcept { return generation_; }
    [[nodiscard]] constexpr bool is_null() const noexcept { return generation_ == 0; }

    // The key as one integer (generation in the high half) and back. from_bits() of a value
    // that no map produced gives a key that matches nothing or the object in that slot.
    [[nodiscard]] constexpr std::uint64_t to_bits() const noexcept {
        return (std::uint64_t{generation_} << 32) | index_;
    }
    [[nodiscard]] static constexpr SlotKey from_bits(std::uint64_t bits) noexcept {
        return SlotKey(static_cast<std::uint32_t>(bits), static_cast<std::uint32_t>(bits >> 32));
    }

    [[nodiscard]] friend constexpr bool operator==(SlotKey, SlotKey) noexcept = default;
    [[nodiscard]] friend constexpr std::strong_ordering operator<=>(SlotKey a, SlotKey b) noexcept {
        return a.to_bits() <=> b.to_bits();
    }

private:
    template <class, class>
    friend class SlotMap;
    template <class, bool>
    friend class detail::SlotMapIterator;

    constexpr SlotKey(std::uint32_t index, std::uint32_t generation) noexcept
        : index_(index), generation_(generation) {}

    std::uint32_t index_ = 0;
    std::uint32_t generation_ = 0;
};

template <class Tag>
struct Hash<SlotKey<Tag>> {
    using is_avalanching = void;
    [[nodiscard]] constexpr std::size_t operator()(SlotKey<Tag> key) const noexcept {
        return static_cast<std::size_t>(hash_mix(key.to_bits()));
    }
};

namespace detail {

template <class Map, bool Const>
class SlotMapIterator {
    using MapPointer = std::conditional_t<Const, const Map*, Map*>;

public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = typename Map::value_type;
    using difference_type = std::ptrdiff_t;
    using reference = std::conditional_t<Const, const value_type&, value_type&>;
    using pointer = std::conditional_t<Const, const value_type*, value_type*>;
    using Key = typename Map::Key;

    SlotMapIterator() noexcept = default;
    SlotMapIterator(MapPointer map, std::uint32_t index) noexcept : map_(map), index_(index) {
        skip_free();
    }
    template <bool OtherConst>
        requires(Const && !OtherConst)
    SlotMapIterator(const SlotMapIterator<Map, OtherConst>& other) noexcept
        : map_(other.map_), index_(other.index_) {}

    [[nodiscard]] reference operator*() const noexcept { return map_->values_.data()[index_]; }
    [[nodiscard]] pointer operator->() const noexcept { return map_->values_.data() + index_; }
    // The key of the object this iterator points to.
    [[nodiscard]] Key key() const noexcept { return Key(index_, map_->generations_[index_]); }

    SlotMapIterator& operator++() noexcept {
        ++index_;
        skip_free();
        return *this;
    }
    SlotMapIterator operator++(int) noexcept {
        SlotMapIterator old = *this;
        ++*this;
        return old;
    }

    [[nodiscard]] friend bool operator==(const SlotMapIterator& a,
                                         const SlotMapIterator& b) noexcept {
        return a.index_ == b.index_;
    }

private:
    template <class, bool>
    friend class SlotMapIterator;
    template <class, class>
    friend class degitx::SlotMap;

    void skip_free() noexcept {
        const auto end = static_cast<std::uint32_t>(map_->generations_.size());
        while (index_ < end && !Map::is_live(map_->generations_[index_])) {
            ++index_;
        }
    }

    MapPointer map_ = nullptr;
    std::uint32_t index_ = 0;
};

} // namespace detail

template <class T, class Tag = T>
class SlotMap {
    static_assert(std::is_object_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>,
                  "SlotMap elements must be non-const, non-volatile object types");
    static_assert(std::is_nothrow_destructible_v<T>,
                  "SlotMap elements must not throw on destruction");

public:
    using Key = SlotKey<Tag>;
    using value_type = T;
    using size_type = std::size_t;
    using iterator = detail::SlotMapIterator<SlotMap, false>;
    using const_iterator = detail::SlotMapIterator<SlotMap, true>;

    // The first growth allocates this many slots.
    static constexpr size_type kMinCapacity = 8;

    SlotMap() noexcept = default;

    // Copies keep the keys: a key of the original finds the copy of its object in the copy.
    SlotMap(const SlotMap& other) : values_(other.generations_.size()), size_(other.size_) {
        generations_.reserve(other.generations_.size());
        free_.reserve(other.generations_.size()); // release() relies on room for every slot
        free_.assign(other.free_.begin(), other.free_.end());
        // If a copy throws, destroy the objects copied so far (the destructor will not run).
        auto undo = ScopeExit{[this]() noexcept { destroy_all(); }};
        for (std::size_t i = 0; i < other.generations_.size(); ++i) {
            if (is_live(other.generations_[i])) {
                std::construct_at(values_.data() + i, other.values_.data()[i]);
            }
            generations_.push_back(other.generations_[i]); // after the object: destroy_all()
        } // destroys only live slots
        undo.release();
    }

    SlotMap(SlotMap&& other) noexcept
        : values_(std::move(other.values_)),
          generations_(std::move(other.generations_)),
          free_(std::move(other.free_)),
          size_(std::exchange(other.size_, 0)) {
        other.generations_.clear();
        other.free_.clear();
    }

    SlotMap& operator=(const SlotMap& other) {
        if (this != &other) {
            SlotMap(other).swap(*this);
        }
        return *this;
    }
    SlotMap& operator=(SlotMap&& other) noexcept {
        if (this != &other) {
            SlotMap(std::move(other)).swap(*this);
        }
        return *this;
    }

    ~SlotMap() { destroy_all(); }

    // --- Capacity ---------------------------------------------------------------------------

    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] size_type size() const noexcept { return size_; }
    [[nodiscard]] size_type capacity() const noexcept { return values_.capacity(); }
    [[nodiscard]] static constexpr size_type max_size() noexcept {
        return (std::min)(size_type{(std::numeric_limits<std::uint32_t>::max)()} - 1,
                          static_cast<size_type>((std::numeric_limits<std::ptrdiff_t>::max)()) /
                              sizeof(T));
    }

    // Makes room for `count` objects in total without moving them again.
    void reserve(size_type count) {
        if (count > capacity()) {
            DEGITX_CHECK_MSG(count <= max_size(), "SlotMap: {} objects exceed max_size()", count);
            reallocate(count);
        }
    }

    // --- Lookup -----------------------------------------------------------------------------

    [[nodiscard]] bool contains(Key key) const noexcept {
        return key.index_ < generations_.size() && generations_[key.index_] == key.generation_ &&
               !key.is_null();
    }

    // The object of `key`, or null if it was erased (or the key is null).
    [[nodiscard]] T* get(Key key) noexcept {
        return contains(key) ? values_.data() + key.index_ : nullptr;
    }
    [[nodiscard]] const T* get(Key key) const noexcept {
        return contains(key) ? values_.data() + key.index_ : nullptr;
    }

    // The object of `key`, which must be live (checked).
    [[nodiscard]] T& operator[](Key key) noexcept {
        DEGITX_CHECK_MSG(contains(key), "SlotMap: stale or null key");
        return values_.data()[key.index_];
    }
    [[nodiscard]] const T& operator[](Key key) const noexcept {
        DEGITX_CHECK_MSG(contains(key), "SlotMap: stale or null key");
        return values_.data()[key.index_];
    }

    // --- Modifiers --------------------------------------------------------------------------

    // Constructs an object and returns its key. Strong exception guarantee.
    template <class... Args>
    Key emplace(Args&&... args) {
        std::uint32_t index = 0;
        if (!free_.empty()) {
            index = free_.back();
            std::construct_at(values_.data() + index, std::forward<Args>(args)...);
            free_.pop_back();
        } else {
            const size_type slots = generations_.size();
            DEGITX_CHECK_MSG(slots < max_size(), "SlotMap: size overflow");
            if (slots == capacity()) {
                grow_and_emplace(std::forward<Args>(args)...);
            } else {
                generations_.reserve(slots + 1); // the only step left that can fail
                std::construct_at(values_.data() + slots, std::forward<Args>(args)...);
            }
            generations_.push_back(0);
            index = static_cast<std::uint32_t>(slots);
        }
        ++size_;
        return Key(index, ++generations_[index]); // odd: live
    }

    Key insert(const T& value) { return emplace(value); }
    Key insert(T&& value) { return emplace(std::move(value)); }

    // Destroys the object of `key`; false if it was not live.
    bool erase(Key key) noexcept {
        if (!contains(key)) {
            return false;
        }
        release(key.index_);
        return true;
    }

    // Erases the object at `pos` and returns an iterator to the next one.
    iterator erase(const_iterator pos) noexcept {
        DEGITX_ASSERT(pos.map_ == this && pos.index_ < generations_.size() &&
                      is_live(generations_[pos.index_]));
        release(pos.index_);
        return iterator(this, pos.index_ + 1);
    }

    // Moves the object out and erases it; nullopt if `key` is not live.
    [[nodiscard]] std::optional<T> take(Key key) {
        if (!contains(key)) {
            return std::nullopt;
        }
        std::optional<T> value(std::move(values_.data()[key.index_]));
        release(key.index_);
        return value;
    }

    // Erases every object for which pred(object) is true; returns how many.
    template <class Predicate>
    size_type erase_if(Predicate pred) {
        size_type erased = 0;
        for (std::uint32_t i = 0; i < generations_.size(); ++i) {
            if (is_live(generations_[i]) && pred(std::as_const(values_.data()[i]))) {
                release(i);
                ++erased;
            }
        }
        return erased;
    }

    // Destroys every object; every key handed out so far stops matching. Keeps the memory.
    void clear() noexcept {
        for (std::uint32_t i = 0; i < generations_.size(); ++i) {
            if (is_live(generations_[i])) {
                release(i);
            }
        }
    }

    void swap(SlotMap& other) noexcept {
        values_.swap(other.values_);
        generations_.swap(other.generations_);
        free_.swap(other.free_);
        std::swap(size_, other.size_);
    }
    friend void swap(SlotMap& a, SlotMap& b) noexcept { a.swap(b); }

    // --- Iteration (slot order; erase(pos) is the only change allowed while iterating) -------

    [[nodiscard]] iterator begin() noexcept { return iterator(this, 0); }
    [[nodiscard]] const_iterator begin() const noexcept { return const_iterator(this, 0); }
    [[nodiscard]] iterator end() noexcept { return iterator(this, slot_count()); }
    [[nodiscard]] const_iterator end() const noexcept { return const_iterator(this, slot_count()); }

private:
    template <class, bool>
    friend class detail::SlotMapIterator;
    friend struct detail::SlotMapTestAccess;

    // Odd generations are live, even ones free; 0 is never live, so a null key matches nothing.
    [[nodiscard]] static constexpr bool is_live(std::uint32_t generation) noexcept {
        return (generation & 1U) != 0;
    }

    [[nodiscard]] std::uint32_t slot_count() const noexcept {
        return static_cast<std::uint32_t>(generations_.size());
    }

    // NOLINTNEXTLINE(bugprone-exception-escape): push_back never reallocates here, see below
    void release(std::uint32_t index) noexcept {
        std::destroy_at(values_.data() + index);
        --size_;
        // The last live generation is 0xffff'ffff: the next one would wrap to 0 and old keys
        // would match again, so the slot is retired (never put back on the free list).
        if (++generations_[index] != 0) {
            free_.push_back(index); // cannot fail: free_ holds room for every slot
        }
    }

    void destroy_all() noexcept {
        if constexpr (!std::is_trivially_destructible_v<T>) {
            for (std::size_t i = 0; i < generations_.size(); ++i) {
                if (is_live(generations_[i])) {
                    std::destroy_at(values_.data() + i);
                }
            }
        }
    }

    // Moves the live objects to a block of `new_capacity` (strong guarantee). The bookkeeping
    // vectors grow first: once objects have moved, nothing may fail.
    void reallocate(size_type new_capacity) {
        generations_.reserve(new_capacity);
        free_.reserve(new_capacity);
        detail::RawBuffer<T> next(new_capacity);
        move_live_into(next.data());
        destroy_all();
        values_.swap(next);
    }

    void move_live_into(T* target) {
        std::size_t done = 0;
        auto undo = ScopeExit{[&]() noexcept {
            for (std::size_t i = 0; i < done; ++i) {
                if (is_live(generations_[i])) {
                    std::destroy_at(target + i);
                }
            }
        }};
        for (; done < generations_.size(); ++done) {
            if (is_live(generations_[done])) {
                detail::uninitialized_move_if_noexcept(values_.data() + done,
                                                       values_.data() + done + 1, target + done);
            }
        }
        undo.release();
    }

    // Slow path of emplace on a full block: the new object is constructed first, because the
    // arguments may refer to objects that are about to move.
    template <class... Args>
    DEGITX_NOINLINE void grow_and_emplace(Args&&... args) {
        const size_type slots = generations_.size();
        const size_type new_capacity =
            (std::min)(slots == 0 ? kMinCapacity : slots * 2, max_size());
        generations_.reserve(new_capacity);
        free_.reserve(new_capacity);
        detail::RawBuffer<T> next(new_capacity);
        T* const element = std::construct_at(next.data() + slots, std::forward<Args>(args)...);
        auto destroy_element = ScopeExit{[element]() noexcept { std::destroy_at(element); }};
        move_live_into(next.data());
        destroy_element.release();
        destroy_all();
        values_.swap(next);
    }

    detail::RawBuffer<T> values_;
    std::vector<std::uint32_t> generations_; // one per slot ever used
    std::vector<std::uint32_t> free_;        // free slots, reused last-freed first
    size_type size_ = 0;
};

} // namespace degitx
