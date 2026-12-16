#pragma once

// SmallVector<T, N>: a std::vector-like sequence that keeps up to N elements inside the object
// and moves to the heap beyond that. For short sequences built in hot code (header lists,
// argument lists, path segments), where a heap allocation would cost more than the work.
//
// Semantics follow std::vector, with these differences:
//   - Moving a vector whose elements are inline moves the elements one by one (O(size)) and
//     invalidates iterators into the source; a heap-backed vector is moved by pointer as usual.
//     The moved-from vector is empty.
//   - Size overflow (more than max_size() elements) is a checked failure (DEGITX_CHECK), not
//     std::length_error. Out of memory throws std::bad_alloc from std::allocator, i.e. it is
//     fatal for code built on degitx (ARCHITECTURE §6.3).
//   - No allocator parameter: SmallVector exists to avoid the heap; use std::pmr::vector to
//     allocate from an arena.
//
// Exception safety for element types whose operations may throw: growth gives the strong
// guarantee (elements are moved only if their move constructor is noexcept, otherwise copied);
// emplace_back/push_back are strong; insert/erase in the middle and assign are basic, as in
// std::vector. Element-access preconditions (index < size(), non-empty for front/back/pop_back,
// iterators into this vector) are DEGITX_ASSERTs. Iterator-range arguments must not point into
// the vector itself. Not thread-safe.

#include <degitx/core/assert.hpp>
#include <degitx/core/compiler.hpp>
#include <degitx/core/detail/uninitialized.hpp>
#include <degitx/core/scope_exit.hpp>

#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <type_traits>
#include <utility>

namespace degitx {

// Over-aligned element types pad the object (MSVC C4324).
DEGITX_DISABLE_PADDING_WARNING_BEGIN

template <class T, std::size_t N>
class SmallVector {
    static_assert(N > 0, "SmallVector needs an inline capacity; use std::vector otherwise");
    static_assert(std::is_object_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>,
                  "SmallVector elements must be non-const, non-volatile object types");
    static_assert(std::is_nothrow_destructible_v<T>,
                  "SmallVector elements must not throw on destruction");

public:
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = T&;
    using const_reference = const T&;
    using pointer = T*;
    using const_pointer = const T*;
    using iterator = T*;
    using const_iterator = const T*;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    // --- Construction ---------------------------------------------------------------------

    SmallVector() noexcept : data_(inline_data()) {}

    explicit SmallVector(size_type count) : SmallVector() { resize(count); }

    SmallVector(size_type count, const T& value) : SmallVector() { assign(count, value); }

    template <std::input_iterator It>
    SmallVector(It first, It last) : SmallVector() {
        assign(first, last);
    }

    SmallVector(std::initializer_list<T> values) : SmallVector() {
        assign(values.begin(), values.end());
    }

    SmallVector(const SmallVector& other) : SmallVector() { assign(other.begin(), other.end()); }

    SmallVector(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : SmallVector() {
        if (!other.is_inline()) {
            steal_heap(other);
        } else {
            std::uninitialized_move(other.data_, other.data_ + other.size_, data_);
            size_ = other.size_;
            other.clear();
        }
    }

    SmallVector& operator=(const SmallVector& other) {
        if (this != &other) {
            assign(other.begin(), other.end());
        }
        return *this;
    }

    // Only move-constructs elements (never assigns), so element types with const members work.
    SmallVector& operator=(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
        if (this == &other) {
            return *this;
        }
        clear();
        if (!other.is_inline()) {
            release_heap();
            steal_heap(other);
            return *this;
        }
        // Inline elements of `other` fit into our storage, which holds at least N.
        std::uninitialized_move(other.data_, other.data_ + other.size_, data_);
        size_ = other.size_;
        other.clear();
        return *this;
    }

    SmallVector& operator=(std::initializer_list<T> values) {
        assign(values.begin(), values.end());
        return *this;
    }

    ~SmallVector() {
        clear();
        release_heap();
    }

    void assign(size_type count, const T& value) {
        if (count > capacity_) {
            T copy(value); // `value` may be an element of this vector
            clear();
            reallocate(checked_capacity(count));
            std::uninitialized_fill_n(data_, count, copy);
            size_ = count;
            return;
        }
        std::fill_n(data_, (std::min)(count, size_), value);
        if (count > size_) {
            std::uninitialized_fill_n(data_ + size_, count - size_, value);
        } else {
            std::destroy(data_ + count, data_ + size_);
        }
        size_ = count;
    }

    template <std::input_iterator It>
    void assign(It first, It last) {
        if constexpr (std::forward_iterator<It>) {
            const size_type count = checked_capacity(range_size(first, last));
            if (count > capacity_) {
                detail::RawBuffer<T> next(count);
                std::uninitialized_copy(first, last, next.data());
                replace_storage(next.release(), count);
                size_ = count;
                return;
            }
            if (count <= size_) {
                T* new_end = std::copy(first, last, data_);
                std::destroy(new_end, data_ + size_);
            } else {
                It middle = std::next(first, static_cast<difference_type>(size_));
                std::copy(first, middle, data_);
                std::uninitialized_copy(middle, last, data_ + size_);
            }
            size_ = count;
        } else {
            clear();
            for (; first != last; ++first) {
                emplace_back(*first);
            }
        }
    }

    void assign(std::initializer_list<T> values) { assign(values.begin(), values.end()); }

    // --- Element access -------------------------------------------------------------------

    [[nodiscard]] T& operator[](size_type index) noexcept {
        DEGITX_ASSERT(index < size_);
        return data_[index];
    }
    [[nodiscard]] const T& operator[](size_type index) const noexcept {
        DEGITX_ASSERT(index < size_);
        return data_[index];
    }
    [[nodiscard]] T& front() noexcept { return (*this)[0]; }
    [[nodiscard]] const T& front() const noexcept { return (*this)[0]; }
    [[nodiscard]] T& back() noexcept {
        DEGITX_ASSERT(size_ > 0);
        return data_[size_ - 1];
    }
    [[nodiscard]] const T& back() const noexcept {
        DEGITX_ASSERT(size_ > 0);
        return data_[size_ - 1];
    }
    [[nodiscard]] T* data() noexcept { return data_; }
    [[nodiscard]] const T* data() const noexcept { return data_; }

    // --- Iterators ------------------------------------------------------------------------

    [[nodiscard]] iterator begin() noexcept { return data_; }
    [[nodiscard]] const_iterator begin() const noexcept { return data_; }
    [[nodiscard]] const_iterator cbegin() const noexcept { return data_; }
    [[nodiscard]] iterator end() noexcept { return data_ + size_; }
    [[nodiscard]] const_iterator end() const noexcept { return data_ + size_; }
    [[nodiscard]] const_iterator cend() const noexcept { return data_ + size_; }
    [[nodiscard]] reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    [[nodiscard]] const_reverse_iterator rbegin() const noexcept {
        return const_reverse_iterator(end());
    }
    [[nodiscard]] const_reverse_iterator crbegin() const noexcept { return rbegin(); }
    [[nodiscard]] reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    [[nodiscard]] const_reverse_iterator rend() const noexcept {
        return const_reverse_iterator(begin());
    }
    [[nodiscard]] const_reverse_iterator crend() const noexcept { return rend(); }

    // --- Capacity -------------------------------------------------------------------------

    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] size_type size() const noexcept { return size_; }
    [[nodiscard]] size_type capacity() const noexcept { return capacity_; }
    [[nodiscard]] static constexpr size_type inline_capacity() noexcept { return N; }
    [[nodiscard]] static constexpr size_type max_size() noexcept {
        // NOLINTNEXTLINE(bugprone-sizeof-expression): T may legitimately be a pointer
        return static_cast<size_type>((std::numeric_limits<difference_type>::max)()) / sizeof(T);
    }
    // True while the elements live inside the object (no heap block is owned).
    [[nodiscard]] bool is_inline() const noexcept { return data_ == inline_data(); }

    // Ensures capacity() >= new_capacity, allocating exactly new_capacity if it grows.
    void reserve(size_type new_capacity) {
        if (new_capacity > capacity_) {
            reallocate(checked_capacity(new_capacity));
        }
    }

    // Releases unused heap capacity; moves the elements back inside the object if they fit.
    void shrink_to_fit() {
        if (is_inline() || size_ == capacity_) {
            return;
        }
        if (size_ <= N) {
            T* const target = inline_data();
            detail::uninitialized_move_if_noexcept(data_, data_ + size_, target);
            std::destroy(data_, data_ + size_);
            std::allocator<T>{}.deallocate(data_, capacity_);
            data_ = target;
            capacity_ = N;
        } else {
            reallocate(size_);
        }
    }

    // --- Modifiers ------------------------------------------------------------------------

    void clear() noexcept {
        std::destroy(data_, data_ + size_);
        size_ = 0;
    }

    template <class... Args>
    T& emplace_back(Args&&... args) {
        if (size_ == capacity_) [[unlikely]] {
            return grow_and_emplace(size_, std::forward<Args>(args)...);
        }
        T* element = std::construct_at(data_ + size_, std::forward<Args>(args)...);
        ++size_;
        return *element;
    }

    void push_back(const T& value) { emplace_back(value); }
    void push_back(T&& value) { emplace_back(std::move(value)); }

    void pop_back() noexcept {
        DEGITX_ASSERT(size_ > 0);
        --size_;
        std::destroy_at(data_ + size_);
    }

    template <class... Args>
    iterator emplace(const_iterator position, Args&&... args) {
        const size_type index = index_of(position);
        if (size_ == capacity_) {
            return std::addressof(grow_and_emplace(index, std::forward<Args>(args)...));
        }
        if (index == size_) {
            std::construct_at(data_ + size_, std::forward<Args>(args)...);
            ++size_;
            return data_ + index;
        }
        // Build the element first: the arguments may refer to elements about to be shifted.
        T value(std::forward<Args>(args)...);
        std::construct_at(data_ + size_, std::move(data_[size_ - 1]));
        ++size_;
        std::move_backward(data_ + index, data_ + size_ - 2, data_ + size_ - 1);
        data_[index] = std::move(value);
        return data_ + index;
    }

    iterator insert(const_iterator position, const T& value) { return emplace(position, value); }
    iterator insert(const_iterator position, T&& value) {
        return emplace(position, std::move(value));
    }

    iterator insert(const_iterator position, size_type count, const T& value) {
        const size_type index = index_of(position);
        if (count == 0) {
            return data_ + index;
        }
        const size_type old_size = size_;
        if (count > capacity_ - size_) {
            T copy(value); // `value` may be an element of this vector
            reallocate(next_capacity(count));
            std::uninitialized_fill_n(data_ + size_, count, copy);
        } else {
            std::uninitialized_fill_n(data_ + size_, count, value);
        }
        size_ += count;
        std::rotate(data_ + index, data_ + old_size, data_ + size_);
        return data_ + index;
    }

    template <std::input_iterator It>
    iterator insert(const_iterator position, It first, It last) {
        const size_type index = index_of(position);
        const size_type old_size = size_;
        if constexpr (std::forward_iterator<It>) {
            const size_type count = range_size(first, last);
            if (count > capacity_ - size_) {
                reallocate(next_capacity(count));
            }
            std::uninitialized_copy(first, last, data_ + size_);
            size_ += count;
        } else {
            for (; first != last; ++first) {
                emplace_back(*first);
            }
        }
        std::rotate(data_ + index, data_ + old_size, data_ + size_);
        return data_ + index;
    }

    iterator insert(const_iterator position, std::initializer_list<T> values) {
        return insert(position, values.begin(), values.end());
    }

    iterator erase(const_iterator position) {
        DEGITX_ASSERT(position != cend());
        return erase(position, position + 1);
    }

    iterator erase(const_iterator first, const_iterator last) {
        const size_type first_index = index_of(first);
        const size_type last_index = index_of(last);
        DEGITX_ASSERT(first_index <= last_index);
        if (first_index != last_index) {
            T* new_end = std::move(data_ + last_index, data_ + size_, data_ + first_index);
            std::destroy(new_end, data_ + size_);
            size_ -= last_index - first_index;
        }
        return data_ + first_index;
    }

    // New elements are value-initialized (zero for arithmetic types).
    void resize(size_type count) {
        if (count <= size_) {
            std::destroy(data_ + count, data_ + size_);
        } else {
            if (count > capacity_) {
                reallocate(next_capacity(count - size_));
            }
            std::uninitialized_value_construct(data_ + size_, data_ + count);
        }
        size_ = count;
    }

    void resize(size_type count, const T& value) {
        if (count <= size_) {
            std::destroy(data_ + count, data_ + size_);
        } else if (count > capacity_) {
            T copy(value); // `value` may be an element of this vector
            reallocate(next_capacity(count - size_));
            std::uninitialized_fill(data_ + size_, data_ + count, copy);
        } else {
            std::uninitialized_fill(data_ + size_, data_ + count, value);
        }
        size_ = count;
    }

    void swap(SmallVector& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
        if (this == &other) {
            return;
        }
        if (!is_inline() && !other.is_inline()) {
            std::swap(data_, other.data_);
            std::swap(size_, other.size_);
            std::swap(capacity_, other.capacity_);
            return;
        }
        SmallVector tmp(std::move(other));
        other = std::move(*this);
        *this = std::move(tmp);
    }

    friend void swap(SmallVector& a, SmallVector& b) noexcept(noexcept(a.swap(b))) { a.swap(b); }

    // --- Comparison -----------------------------------------------------------------------

    [[nodiscard]] friend bool operator==(const SmallVector& a, const SmallVector& b)
        requires std::equality_comparable<T>
    {
        return std::equal(a.begin(), a.end(), b.begin(), b.end());
    }

    [[nodiscard]] friend auto operator<=>(const SmallVector& a, const SmallVector& b)
        requires std::three_way_comparable<T>
    {
        return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end());
    }

private:
    // The pointer only names the storage; elements are created there with construct_at.
    [[nodiscard]] T* inline_data() noexcept { return reinterpret_cast<T*>(&storage_); }
    [[nodiscard]] const T* inline_data() const noexcept {
        return reinterpret_cast<const T*>(&storage_);
    }

    [[nodiscard]] size_type index_of(const_iterator position) const noexcept {
        DEGITX_ASSERT(position >= cbegin() && position <= cend());
        return static_cast<size_type>(position - cbegin());
    }

    template <class It>
    [[nodiscard]] static size_type range_size(It first, It last) {
        const auto distance = std::distance(first, last);
        DEGITX_ASSERT(distance >= 0);
        return static_cast<size_type>(distance);
    }

    [[nodiscard]] static size_type checked_capacity(size_type count) {
        DEGITX_CHECK_MSG(count <= max_size(), "SmallVector: {} elements exceed max_size()", count);
        return count;
    }

    // Capacity for `extra` more elements: geometric growth, never below what is required.
    [[nodiscard]] size_type next_capacity(size_type extra) const {
        DEGITX_CHECK_MSG(extra <= max_size() - size_, "SmallVector: size overflow");
        const size_type required = size_ + extra;
        const size_type doubled = capacity_ > max_size() / 2 ? max_size() : capacity_ * 2;
        return (std::max)(required, doubled);
    }

    void reallocate(size_type new_capacity) {
        // Read the range before allocating: operator new is opaque to the optimizer, which would
        // otherwise reload the members and (GCC -Warray-bounds) reason about impossible paths.
        T* const first = data_;
        T* const last = data_ + size_;
        detail::RawBuffer<T> next(new_capacity);
        detail::uninitialized_move_if_noexcept(first, last, next.data());
        replace_storage(next.release(), new_capacity);
    }

    // Destroys the current elements and frees the heap block; the caller sets size_.
    void replace_storage(T* new_data, size_type new_capacity) noexcept {
        std::destroy(data_, data_ + size_);
        release_heap();
        data_ = new_data;
        capacity_ = new_capacity;
    }

    void release_heap() noexcept {
        if (!is_inline()) {
            std::allocator<T>{}.deallocate(data_, capacity_);
            data_ = inline_data();
            capacity_ = N;
        }
    }

    // Takes the heap block of `other`; this vector must be empty and inline.
    void steal_heap(SmallVector& other) noexcept {
        data_ = std::exchange(other.data_, other.inline_data());
        size_ = std::exchange(other.size_, 0);
        capacity_ = std::exchange(other.capacity_, N);
    }

    // Slow path of emplace_back/emplace on a full vector. The new element is constructed in
    // the new block before the old elements move, because the arguments may refer to them.
    template <class... Args>
    DEGITX_NOINLINE T& grow_and_emplace(size_type index, Args&&... args) {
        const size_type new_capacity = next_capacity(1);
        detail::RawBuffer<T> next(new_capacity);
        T* const new_data = next.data();
        T* const element = std::construct_at(new_data + index, std::forward<Args>(args)...);
        auto destroy_element = ScopeExit{[element]() noexcept { std::destroy_at(element); }};
        detail::uninitialized_move_if_noexcept(data_, data_ + index, new_data);
        auto destroy_prefix =
            ScopeExit{[new_data, index]() noexcept { std::destroy(new_data, new_data + index); }};
        detail::uninitialized_move_if_noexcept(data_ + index, data_ + size_, element + 1);
        destroy_prefix.release();
        destroy_element.release();
        replace_storage(next.release(), new_capacity);
        ++size_;
        return *element;
    }

    T* data_;
    size_type size_ = 0;
    size_type capacity_ = N;
    alignas(T) std::byte storage_[N * sizeof(T)]; // NOLINT(bugprone-sizeof-expression)
};

DEGITX_DISABLE_PADDING_WARNING_END

// Removes every element equal to `value` / satisfying `predicate`; returns how many were removed
// (std::erase / std::erase_if for SmallVector).
template <class T, std::size_t N, class U>
typename SmallVector<T, N>::size_type erase(SmallVector<T, N>& vector, const U& value) {
    const auto new_end = std::remove(vector.begin(), vector.end(), value);
    const auto removed = static_cast<typename SmallVector<T, N>::size_type>(vector.end() - new_end);
    vector.erase(new_end, vector.end());
    return removed;
}

template <class T, std::size_t N, class Predicate>
typename SmallVector<T, N>::size_type erase_if(SmallVector<T, N>& vector, Predicate predicate) {
    const auto new_end = std::remove_if(vector.begin(), vector.end(), predicate);
    const auto removed = static_cast<typename SmallVector<T, N>::size_type>(vector.end() - new_end);
    vector.erase(new_end, vector.end());
    return removed;
}

} // namespace degitx
