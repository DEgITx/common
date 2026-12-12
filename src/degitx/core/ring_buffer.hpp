#pragma once

// RingBuffer<T>: a growable double-ended queue in one power-of-two block, with random access.
//
// For FIFO queues inside one thread: a connection's pending sends, an event loop's ready list,
// a bounded history (`if (ring.size() == limit) ring.pop_front(); ring.push_back(x);`).
// Compared with std::deque it holds no memory until the first push (libstdc++ allocates on
// construction), keeps all elements in a single block, and its pushes and pops are a mask and
// an increment.
//
// Elements live exactly as long as they are in the ring: pop_front/pop_back destroy them, and T
// needs no default constructor. Growth doubles the block (strong exception guarantee, elements
// moved only if their move constructor is noexcept); the block shrinks only on shrink_to_fit().
// Iterators are random-access and are invalidated by any push (which may reallocate) and by
// pops of the elements they refer to; indices count from the front. Size overflow is a checked
// failure. Element-access preconditions are DEGITX_ASSERTs. Not thread-safe; see SpscQueue and
// MpmcQueue for cross-thread queues.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/uninitialized.hpp>
#include <degitx/core/scope_exit.hpp>

#include <algorithm>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>

namespace degitx {

namespace detail {

template <class Ring, bool Const>
class RingIterator {
    using RingPointer = std::conditional_t<Const, const Ring*, Ring*>;

public:
    using iterator_concept = std::random_access_iterator_tag;
    using iterator_category = std::random_access_iterator_tag;
    using value_type = typename Ring::value_type;
    using difference_type = std::ptrdiff_t;
    using reference = std::conditional_t<Const, const value_type&, value_type&>;
    using pointer = std::conditional_t<Const, const value_type*, value_type*>;

    RingIterator() noexcept = default;
    RingIterator(RingPointer ring, std::size_t index) noexcept : ring_(ring), index_(index) {}

    // iterator -> const_iterator
    template <bool OtherConst>
        requires(Const && !OtherConst)
    RingIterator(const RingIterator<Ring, OtherConst>& other) noexcept
        : ring_(other.ring_), index_(other.index_) {}

    [[nodiscard]] reference operator*() const noexcept { return (*ring_)[index_]; }
    [[nodiscard]] pointer operator->() const noexcept { return std::addressof(**this); }
    [[nodiscard]] reference operator[](difference_type n) const noexcept {
        return (*ring_)[index_ + static_cast<std::size_t>(n)];
    }

    RingIterator& operator++() noexcept {
        ++index_;
        return *this;
    }
    RingIterator operator++(int) noexcept {
        RingIterator old = *this;
        ++index_;
        return old;
    }
    RingIterator& operator--() noexcept {
        --index_;
        return *this;
    }
    RingIterator operator--(int) noexcept {
        RingIterator old = *this;
        --index_;
        return old;
    }
    RingIterator& operator+=(difference_type n) noexcept {
        index_ += static_cast<std::size_t>(n);
        return *this;
    }
    RingIterator& operator-=(difference_type n) noexcept {
        index_ -= static_cast<std::size_t>(n);
        return *this;
    }

    [[nodiscard]] friend RingIterator operator+(RingIterator it, difference_type n) noexcept {
        return it += n;
    }
    [[nodiscard]] friend RingIterator operator+(difference_type n, RingIterator it) noexcept {
        return it += n;
    }
    [[nodiscard]] friend RingIterator operator-(RingIterator it, difference_type n) noexcept {
        return it -= n;
    }
    [[nodiscard]] friend difference_type operator-(const RingIterator& a,
                                                   const RingIterator& b) noexcept {
        return static_cast<difference_type>(a.index_) - static_cast<difference_type>(b.index_);
    }

    [[nodiscard]] friend bool operator==(const RingIterator& a, const RingIterator& b) noexcept {
        return a.index_ == b.index_;
    }
    [[nodiscard]] friend std::strong_ordering operator<=>(const RingIterator& a,
                                                          const RingIterator& b) noexcept {
        return a.index_ <=> b.index_;
    }

private:
    template <class, bool>
    friend class RingIterator;

    RingPointer ring_ = nullptr;
    std::size_t index_ = 0;
};

} // namespace detail

template <class T>
class RingBuffer {
    static_assert(std::is_object_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>,
                  "RingBuffer elements must be non-const, non-volatile object types");
    static_assert(std::is_nothrow_destructible_v<T>,
                  "RingBuffer elements must not throw on destruction");

public:
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using const_reference = const T&;
    using iterator = detail::RingIterator<RingBuffer, false>;
    using const_iterator = detail::RingIterator<RingBuffer, true>;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    // The first growth allocates this many slots.
    static constexpr size_type kMinCapacity = 8;

    RingBuffer() noexcept = default;

    // Delegating, so the destructor cleans up if copying an element throws.
    RingBuffer(const RingBuffer& other) : RingBuffer() {
        reserve(other.size_);
        for (const T& value : other) {
            emplace_back(value);
        }
    }

    RingBuffer(RingBuffer&& other) noexcept
        : storage_(std::move(other.storage_)),
          head_(std::exchange(other.head_, 0)),
          size_(std::exchange(other.size_, 0)) {}

    RingBuffer& operator=(const RingBuffer& other) {
        if (this != &other) {
            RingBuffer(other).swap(*this);
        }
        return *this;
    }

    RingBuffer& operator=(RingBuffer&& other) noexcept {
        if (this != &other) {
            clear();
            storage_ = std::move(other.storage_);
            head_ = std::exchange(other.head_, 0);
            size_ = std::exchange(other.size_, 0);
        }
        return *this;
    }

    ~RingBuffer() { clear(); }

    // --- Element access (index 0 is the front) ---------------------------------------------

    [[nodiscard]] T& operator[](size_type index) noexcept {
        DEGITX_ASSERT(index < size_);
        return *slot(index);
    }
    [[nodiscard]] const T& operator[](size_type index) const noexcept {
        DEGITX_ASSERT(index < size_);
        return *slot(index);
    }
    [[nodiscard]] T& front() noexcept { return (*this)[0]; }
    [[nodiscard]] const T& front() const noexcept { return (*this)[0]; }
    [[nodiscard]] T& back() noexcept {
        DEGITX_ASSERT(size_ > 0);
        return *slot(size_ - 1);
    }
    [[nodiscard]] const T& back() const noexcept {
        DEGITX_ASSERT(size_ > 0);
        return *slot(size_ - 1);
    }

    // --- Iterators ------------------------------------------------------------------------

    [[nodiscard]] iterator begin() noexcept { return iterator(this, 0); }
    [[nodiscard]] const_iterator begin() const noexcept { return const_iterator(this, 0); }
    [[nodiscard]] const_iterator cbegin() const noexcept { return begin(); }
    [[nodiscard]] iterator end() noexcept { return iterator(this, size_); }
    [[nodiscard]] const_iterator end() const noexcept { return const_iterator(this, size_); }
    [[nodiscard]] const_iterator cend() const noexcept { return end(); }
    [[nodiscard]] reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    [[nodiscard]] const_reverse_iterator rbegin() const noexcept {
        return const_reverse_iterator(end());
    }
    [[nodiscard]] reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    [[nodiscard]] const_reverse_iterator rend() const noexcept {
        return const_reverse_iterator(begin());
    }

    // --- Capacity -------------------------------------------------------------------------

    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] size_type size() const noexcept { return size_; }
    // Always zero or a power of two.
    [[nodiscard]] size_type capacity() const noexcept { return storage_.capacity(); }
    [[nodiscard]] static constexpr size_type max_size() noexcept {
        return std::bit_floor(static_cast<size_type>(std::numeric_limits<difference_type>::max()) /
                              sizeof(T));
    }

    // Ensures capacity() >= new_capacity (rounded up to a power of two).
    void reserve(size_type new_capacity) {
        if (new_capacity > capacity()) {
            DEGITX_CHECK_MSG(new_capacity <= max_size(),
                             "RingBuffer: {} elements exceed max_size()", new_capacity);
            reallocate(std::bit_ceil(new_capacity));
        }
    }

    // Shrinks the block to the smallest power of two that holds the elements; an empty ring
    // releases its memory.
    void shrink_to_fit() {
        const size_type target = size_ == 0 ? 0 : std::bit_ceil(size_);
        if (target < capacity()) {
            reallocate(target);
        }
    }

    // --- Modifiers ------------------------------------------------------------------------

    template <class... Args>
    T& emplace_back(Args&&... args) {
        if (size_ == capacity()) [[unlikely]] {
            return grow_and_emplace(false, std::forward<Args>(args)...);
        }
        T* element = std::construct_at(slot(size_), std::forward<Args>(args)...);
        ++size_;
        return *element;
    }

    template <class... Args>
    T& emplace_front(Args&&... args) {
        if (size_ == capacity()) [[unlikely]] {
            return grow_and_emplace(true, std::forward<Args>(args)...);
        }
        const size_type new_head = (head_ - 1) & mask();
        T* element = std::construct_at(storage_.data() + new_head, std::forward<Args>(args)...);
        head_ = new_head;
        ++size_;
        return *element;
    }

    void push_back(const T& value) { emplace_back(value); }
    void push_back(T&& value) { emplace_back(std::move(value)); }
    void push_front(const T& value) { emplace_front(value); }
    void push_front(T&& value) { emplace_front(std::move(value)); }

    void pop_front() noexcept {
        DEGITX_ASSERT(size_ > 0);
        std::destroy_at(storage_.data() + head_);
        head_ = (head_ + 1) & mask();
        --size_;
    }

    void pop_back() noexcept {
        DEGITX_ASSERT(size_ > 0);
        std::destroy_at(slot(size_ - 1));
        --size_;
    }

    void clear() noexcept {
        if constexpr (!std::is_trivially_destructible_v<T>) {
            for (size_type i = 0; i < size_; ++i) {
                std::destroy_at(slot(i));
            }
        }
        head_ = 0;
        size_ = 0;
    }

    void swap(RingBuffer& other) noexcept {
        storage_.swap(other.storage_);
        std::swap(head_, other.head_);
        std::swap(size_, other.size_);
    }
    friend void swap(RingBuffer& a, RingBuffer& b) noexcept { a.swap(b); }

    [[nodiscard]] friend bool operator==(const RingBuffer& a, const RingBuffer& b)
        requires std::equality_comparable<T>
    {
        return std::equal(a.begin(), a.end(), b.begin(), b.end());
    }

private:
    // With no storage the mask is all ones; slot() is never reached then because size_ == 0.
    [[nodiscard]] size_type mask() const noexcept { return capacity() - 1; }
    [[nodiscard]] T* slot(size_type index) const noexcept {
        return storage_.data() + ((head_ + index) & mask());
    }

    // Moves the elements to the front of `target` (the ring is not modified on an exception).
    void relocate_into(T* target) {
        const size_type first_part = std::min(size_, capacity() - head_);
        T* const source = storage_.data();
        T* const middle = detail::uninitialized_move_if_noexcept(
            source + head_, source + head_ + first_part, target);
        auto destroy_first =
            ScopeExit{[target, middle]() noexcept { std::destroy(target, middle); }};
        detail::uninitialized_move_if_noexcept(source, source + (size_ - first_part), middle);
        destroy_first.release();
    }

    void reallocate(size_type new_capacity) {
        detail::RawBuffer<T> next(new_capacity);
        relocate_into(next.data());
        clear_keeping_size();
        storage_.swap(next);
        head_ = 0;
    }

    // Destroys the elements in the current block without forgetting how many there were.
    void clear_keeping_size() noexcept {
        const size_type size = size_;
        clear();
        size_ = size;
    }

    [[nodiscard]] size_type next_capacity() const {
        const size_type current = capacity();
        DEGITX_CHECK_MSG(current < max_size(), "RingBuffer: size overflow");
        return current == 0 ? std::min(kMinCapacity, max_size()) : current * 2;
    }

    // Slow path of emplace on a full ring. The new element is constructed in the new block
    // before the old elements move, because the arguments may refer to them.
    template <class... Args>
    DEGITX_NOINLINE T& grow_and_emplace(bool at_front, Args&&... args) {
        const size_type new_capacity = next_capacity();
        detail::RawBuffer<T> next(new_capacity);
        T* const new_data = next.data();
        // Front insertion puts the element in the last slot and the old elements from slot 0:
        // with head = new_capacity - 1 they are contiguous modulo the capacity.
        T* const element = std::construct_at(new_data + (at_front ? new_capacity - 1 : size_),
                                             std::forward<Args>(args)...);
        auto destroy_element = ScopeExit{[element]() noexcept { std::destroy_at(element); }};
        relocate_into(new_data);
        destroy_element.release();
        clear_keeping_size();
        storage_.swap(next);
        head_ = at_front ? new_capacity - 1 : 0;
        ++size_;
        return *element;
    }

    detail::RawBuffer<T> storage_;
    size_type head_ = 0;
    size_type size_ = 0;
};

} // namespace degitx
