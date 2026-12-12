#pragma once

// Alignment helpers and AlignedBuffer, an owning block of uninitialized, aligned bytes.

#include <degitx/core/assert.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace degitx {

// `value` rounded up to a multiple of `alignment` (a power of two). The result must fit into
// std::size_t: callers that handle untrusted sizes check `value <= SIZE_MAX - alignment + 1`.
[[nodiscard]] constexpr std::size_t align_up(std::size_t value, std::size_t alignment) noexcept {
    DEGITX_ASSERT(std::has_single_bit(alignment));
    DEGITX_ASSERT(value <= SIZE_MAX - (alignment - 1));
    return (value + (alignment - 1)) & ~(alignment - 1);
}

[[nodiscard]] inline bool is_aligned(const void* pointer, std::size_t alignment) noexcept {
    DEGITX_ASSERT(std::has_single_bit(alignment));
    return (reinterpret_cast<std::uintptr_t>(pointer) & (alignment - 1)) == 0;
}

// An owning, move-only block of `size` uninitialized bytes aligned to `alignment` (a power of
// two, default alignof(std::max_align_t)). For buffers that need stricter alignment than
// std::vector gives (SIMD, cache-line or page aligned I/O). A zero size allocates nothing.
// Out of memory throws std::bad_alloc from operator new, i.e. it is fatal (ARCHITECTURE §6.3).
// Not thread-safe; the bytes are shared state of whoever uses them.
class AlignedBuffer {
public:
    static constexpr std::size_t kDefaultAlignment = alignof(std::max_align_t);

    AlignedBuffer() noexcept = default;

    explicit AlignedBuffer(std::size_t size, std::size_t alignment = kDefaultAlignment)
        : size_(size), alignment_(alignment) {
        DEGITX_CHECK_MSG(std::has_single_bit(alignment),
                         "AlignedBuffer: alignment {} is not a power of two", alignment);
        if (size != 0) {
            data_ = static_cast<std::byte*>(::operator new(size, std::align_val_t{alignment}));
        }
    }

    AlignedBuffer(AlignedBuffer&& other) noexcept
        : data_(std::exchange(other.data_, nullptr)),
          size_(std::exchange(other.size_, 0)),
          alignment_(std::exchange(other.alignment_, kDefaultAlignment)) {}

    AlignedBuffer& operator=(AlignedBuffer&& other) noexcept {
        AlignedBuffer(std::move(other)).swap(*this);
        return *this;
    }

    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;

    ~AlignedBuffer() {
        if (data_ != nullptr) {
            ::operator delete(data_, size_, std::align_val_t{alignment_});
        }
    }

    void swap(AlignedBuffer& other) noexcept {
        std::swap(data_, other.data_);
        std::swap(size_, other.size_);
        std::swap(alignment_, other.alignment_);
    }
    friend void swap(AlignedBuffer& a, AlignedBuffer& b) noexcept { a.swap(b); }

    [[nodiscard]] std::byte* data() noexcept { return data_; }
    [[nodiscard]] const std::byte* data() const noexcept { return data_; }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] std::size_t alignment() const noexcept { return alignment_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    [[nodiscard]] std::span<std::byte> bytes() noexcept { return {data_, size_}; }
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return {data_, size_}; }

    // The buffer viewed as size() / sizeof(T) objects of an implicit-lifetime type T (trivially
    // copyable, so the bytes already form valid objects once written).
    template <class T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] std::span<T> as_span() noexcept {
        DEGITX_ASSERT(alignof(T) <= alignment_);
        return {reinterpret_cast<T*>(data_), size_ / sizeof(T)};
    }

private:
    std::byte* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t alignment_ = kDefaultAlignment;
};

} // namespace degitx
