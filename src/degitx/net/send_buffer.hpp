#pragma once

// SendBuffer: bytes waiting to be sent, as a chain of chunks drained by vectored writes.
//
//   net::SendBuffer out;
//   out.append(header);                       // small copies are packed into one chunk
//   out.append(std::move(body));              // a large string or vector is taken over, not copied
//   DEGITX_CO_TRY(co_await socket.write_all(out));   // gather() + one writev per round
//
//      chunks:  [ sent | pending ] → [ pending ] → [ pending ]
//
// A socket takes what fits in its send buffer; the rest waits for the next writable event.
// Keeping the backlog as chunks makes a partial send O(1) (a cursor moves, drained chunks are
// dropped) and lets gather() hand the whole backlog to one vectored system call.
//
// Small messages stay cheap: copies are packed into the free space of the last chunk (one
// allocation per burst of small messages), the last drained small chunk is kept for reuse (a
// steady drip of small messages allocates nothing), and append_slot() lets a caller build a
// message in place. Chunk storage is never zero-filled.
//
// Memory: size() is what is still to be sent; allocated() is what the chain holds (more: a
// partially sent chunk keeps its whole block, packed chunks their free space). A high-water mark
// against a peer that stops reading should watch allocated(). decay(), called from a periodic
// timer, frees what an idle connection keeps for reuse.
//
// gather() views stay valid until the next pop_front() or clear(): appending never moves bytes
// already queued.
//
// Thread-safety: none (one connection, one thread).

#include <degitx/core/export.hpp>
#include <degitx/net/io.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace degitx::net {

class SendBuffer {
public:
    // Blocks opened for small copies; later small copies are packed into their free space. The
    // first is small: it may hold only the header of a large message, or one message on an idle
    // connection. The block after a full one is larger, as there is a run of small messages.
    static constexpr std::size_t kMinChunkCapacity = 1024;
    static constexpr std::size_t kChunkCapacity = 4096;
    // Owned strings and vectors smaller than this are copied (packed) instead of taken over.
    static constexpr std::size_t kMinAdoptedSize = 1024;
    // gather() stops after this many bytes by default: a socket takes a few hundred KiB at
    // most, and every buffer past that is copied into the kernel and ignored, on every round.
    static constexpr std::size_t kMaxGatherBytes = std::size_t{1024} * 1024;

    SendBuffer() noexcept = default;
    // A moved-from buffer is empty.
    DEGITX_API SendBuffer(SendBuffer&& other) noexcept;
    DEGITX_API SendBuffer& operator=(SendBuffer&& other) noexcept;
    SendBuffer(const SendBuffer&) = delete;
    SendBuffer& operator=(const SendBuffer&) = delete;
    ~SendBuffer() = default;

    // Queues a copy of `bytes`.
    DEGITX_API void append(std::span<const std::byte> bytes);
    void append(std::string_view text) { append(std::as_bytes(std::span(text))); }
    // Queues `text` / `bytes`, taking over their storage (copied if small).
    DEGITX_API void append(std::string&& text);
    DEGITX_API void append(std::vector<std::byte>&& bytes);
    DEGITX_API void append(std::vector<std::uint8_t>&& bytes);

    // Queues `size` bytes of uninitialized space and returns it, to be filled before the next
    // gather() or front(). Packed like a copy.
    [[nodiscard]] DEGITX_API std::span<std::byte> append_slot(std::size_t size);

    // Fills `out` with the front of the queue, in order, stopping after `max_bytes` (the buffer
    // crossing the limit is included whole, so one large chunk is always described). Returns
    // the number of buffers written.
    [[nodiscard]] DEGITX_API std::size_t
    gather(std::span<ConstBuffer> out, std::size_t max_bytes = kMaxGatherBytes) const noexcept;
    // The first contiguous run; empty if nothing is queued.
    [[nodiscard]] DEGITX_API ConstBuffer front() const noexcept;

    // Drops `bytes` sent from the front (at most size()).
    DEGITX_API void pop_front(std::size_t bytes);

    [[nodiscard]] bool empty() const noexcept { return pending_ == 0; }
    // Bytes still to be sent.
    [[nodiscard]] std::size_t size() const noexcept { return pending_; }
    // Bytes held: pending, already sent of a partially sent chunk, free space, the reused block.
    [[nodiscard]] std::size_t allocated() const noexcept { return allocated_ + spare_capacity_; }
    [[nodiscard]] std::size_t chunk_count() const noexcept { return chunks_.size() - head_; }

    // An idle tick: if nothing is queued and nothing was since the previous one, frees the block
    // and the slots kept for reuse.
    DEGITX_API void decay() noexcept;

    // Drops everything and frees all memory.
    DEGITX_API void clear() noexcept;

private:
    using Block = std::unique_ptr<std::byte[]>;
    // What keeps a chunk's bytes alive. Moving it never moves the bytes (heap storage only), so
    // views from gather() survive the growth of the chunk vector.
    using Owner =
        std::variant<Block, std::string, std::vector<std::byte>, std::vector<std::uint8_t>>;

    struct Chunk {
        Owner owner;
        std::byte* data = nullptr;
        std::size_t size = 0;     // bytes queued in the chunk
        std::size_t capacity = 0; // bytes it holds; a block is packed up to here
        std::size_t sent = 0;
    };

    // The last chunk if it is a block with `bytes` of free space.
    [[nodiscard]] DEGITX_API Chunk* packable_tail(std::size_t bytes) noexcept;
    // A new block chunk of at least `bytes` (the reused block if it fits).
    [[nodiscard]] DEGITX_API Chunk& new_block(std::size_t bytes);
    // Queues `bytes` without copying them.
    template <class Bytes>
    void adopt(Bytes&& bytes);
    DEGITX_API void release_front_chunk() noexcept;
    DEGITX_API void reclaim_slots();

    // Live chunks are chunks_[head_ ..]: a vector with a head index instead of a deque, whose
    // blocks would cost an allocation per few chunks (per chunk on MSVC).
    std::vector<Chunk> chunks_;
    std::size_t head_ = 0;
    std::size_t pending_ = 0;
    std::size_t allocated_ = 0; // capacity of the live chunks
    Block spare_;               // one drained block, kept for reuse
    std::size_t spare_capacity_ = 0;
    bool queued_since_decay_ = false;
};

} // namespace degitx::net
