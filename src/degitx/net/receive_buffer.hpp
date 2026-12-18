#pragma once

// ReceiveBuffer: the bytes of a stream between the socket and a parser.
//
//   net::ReceiveBuffer buffer;
//   DEGITX_CO_TRY_ASSIGN(std::size_t n, co_await socket.read_some(buffer));   // prepare + commit
//   while (auto message = parse(buffer.data())) {
//       handle(*message);
//       buffer.consume(message->size());                                     // O(1)
//   }
//
//      |<-- consumed -->|<------ data ------>|<------ free ------>|
//      0              start               end                capacity
//
// prepare(n) returns at least n bytes of free space (usually more: pass all of it to the read),
// commit(n) appends what the read wrote, consume(n) drops parsed bytes from the front without
// moving memory. When everything is consumed both cursors rewind, so the steady state never
// copies; a partial message is moved to the front at most once per bufferful.
//
// Memory: storage is allocated uninitialized (a read overwrites it) and grows by 1.5x. The
// buffer shrinks on its own: a running average of recent demand (what prepare() was asked for,
// or the data held) is sampled whenever the buffer drains, and an allocation more than twice
// that average is reduced to it. decay(), called from a periodic timer, also shrinks buffers of
// idle connections, which never drain or sample. No allocation until the first prepare().
//
// Views and pointers into the buffer are invalidated by prepare(), compact(), decay() and the
// shrink in consume() (when the buffer drains, so no data view survives anyway).
//
// Thread-safety: none (one connection, one thread). Bounds are DEGITX_CHECKed.

#include <degitx/core/assert.hpp>
#include <degitx/core/export.hpp>

#include <cstddef>
#include <memory>
#include <span>
#include <string_view>

namespace degitx::net {

class ReceiveBuffer {
public:
    // The smallest allocation, and the size an idle buffer shrinks back to.
    static constexpr std::size_t kMinCapacity = 1024;

    // Allocates nothing unless `initial_capacity` is given.
    DEGITX_API explicit ReceiveBuffer(std::size_t initial_capacity = 0);

    // A moved-from buffer is empty and unallocated.
    DEGITX_API ReceiveBuffer(ReceiveBuffer&& other) noexcept;
    DEGITX_API ReceiveBuffer& operator=(ReceiveBuffer&& other) noexcept;
    ReceiveBuffer(const ReceiveBuffer&) = delete;
    ReceiveBuffer& operator=(const ReceiveBuffer&) = delete;
    ~ReceiveBuffer() = default;

    // Free space of at least `min_bytes` (moving the data to the front or reallocating).
    [[nodiscard]] DEGITX_API std::span<std::byte> prepare(std::size_t min_bytes);
    // Appends `bytes` written to the front of the span from prepare().
    DEGITX_API void commit(std::size_t bytes);

    // The data received and not consumed yet; writable, for in-place transforms (decryption).
    [[nodiscard]] std::span<const std::byte> data() const noexcept {
        return {storage_.get() + start_, end_ - start_};
    }
    [[nodiscard]] std::span<std::byte> data() noexcept {
        return {storage_.get() + start_, end_ - start_};
    }
    // The data as text (for text protocols).
    [[nodiscard]] std::string_view text() const noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        return {reinterpret_cast<const char*>(storage_.get()) + start_, end_ - start_};
    }
    [[nodiscard]] std::size_t size() const noexcept { return end_ - start_; }
    [[nodiscard]] bool empty() const noexcept { return start_ == end_; }

    // Drops `bytes` from the front. Inline: a parser calls it once per message.
    void consume(std::size_t bytes) {
        DEGITX_CHECK_MSG(bytes <= size(), "consume({}) past the data ({})", bytes, size());
        start_ += bytes;
        if (start_ == end_) {
            drained();
        }
    }

    // Moves the data to the front (prepare() does it when needed).
    DEGITX_API void compact() noexcept;

    // An idle tick: if nothing was received since the previous one, halves the remembered
    // demand and shrinks the allocation if it now exceeds twice that (never below the data, and
    // not when the data fills more than half of it).
    DEGITX_API void decay();

    // Drops the data and keeps the allocation.
    DEGITX_API void clear() noexcept;
    // Drops the data and frees the allocation.
    DEGITX_API void reset() noexcept;

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    // The running average of recent demand that drives shrinking.
    [[nodiscard]] std::size_t watermark() const noexcept { return watermark_; }

private:
    DEGITX_API void drained();
    DEGITX_API void make_room(std::size_t bytes);
    DEGITX_API void grow_to(std::size_t capacity);
    DEGITX_API void reallocate(std::size_t capacity);
    [[nodiscard]] DEGITX_API std::size_t grown_capacity(std::size_t needed) const noexcept;
    DEGITX_API void sample_usage() noexcept;
    DEGITX_API void maybe_shrink();

    std::unique_ptr<std::byte[]> storage_;
    std::size_t capacity_ = 0;
    std::size_t start_ = 0;
    std::size_t end_ = 0;
    std::size_t peak_ = 0;      // the largest demand since the last sample
    std::size_t watermark_ = 0; // exponential average of the samples
    bool received_since_decay_ = false;
};

} // namespace degitx::net
