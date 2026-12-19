#pragma once

// UdpSendBatch, UdpReceiveBatch: many datagrams through a UdpSocket in few system calls.
//
//   net::UdpSendBatch outgoing;
//   outgoing.add(packet, peer);                        // copied in; false if there is no room
//   MutableBuffer room = outgoing.prepare(1200);       // or written where it will leave from
//   outgoing.commit(build_packet(room), peer);
//   net::UdpSendResult result = socket.try_send(outgoing);
//
//   net::UdpReceiveBatch incoming(1500);               // datagrams of up to 1500 bytes
//   while (socket.try_receive(incoming).value()) {
//       for (const net::BatchDatagram& datagram : incoming) {
//           handle(datagram.data, datagram.from);      // valid until the next receive
//       }
//   }
//
// What costs a datagram sender its CPU is the trip through the kernel, once per datagram. Two
// things save it, and both happen behind this interface, with the same datagrams in the same
// order either way:
//   - one system call for many datagrams (sendmmsg and recvmmsg, on Linux and Android);
//   - with UdpOptions::offload, the kernel takes a run of datagrams as one buffer and cuts it up
//     itself, and hands over received runs the same way (UDP_SEGMENT and UDP_GRO on Linux, USO
//     and URO on Windows).
// Elsewhere a batch is one call per datagram.
//
// A batch may be used with any socket, and keeps its memory for the next use. Not thread-safe.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/address.hpp>
#include <degitx/net/io.hpp>
#include <degitx/net/udp.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <span>
#include <vector>

namespace degitx::net {

namespace detail {
struct BatchSender; // platform/socket_api.hpp
} // namespace detail

// What became of a batch that was sent.
struct UdpSendResult {
    // Datagrams the OS took.
    std::size_t sent = 0;
    // Datagrams it refused and that were dropped: no route to their destination, too large, a
    // firewall. The others are not affected.
    std::size_t refused = 0;
    // The send buffer is full: the datagrams not yet sent are still in the batch. Send it again
    // when the socket is writable, or clear() it and treat them as lost on the way.
    bool would_block = false;
    // Why the first refused datagram was.
    Status error;
};

class UdpSendBatch {
public:
    static constexpr std::size_t kDefaultCapacity = std::size_t{256} * 1024;

    // Holds datagrams of `capacity` bytes together.
    DEGITX_API explicit UdpSendBatch(std::size_t capacity = kDefaultCapacity);
    UdpSendBatch(const UdpSendBatch&) = delete;
    UdpSendBatch& operator=(const UdpSendBatch&) = delete;
    UdpSendBatch(UdpSendBatch&&) = delete;
    UdpSendBatch& operator=(UdpSendBatch&&) = delete;
    ~UdpSendBatch() = default;

    // Adds a copy of `data` for `to`. false, adding nothing, if there is no room: send the batch
    // first. DEGITX_CHECK: the datagram is not larger than the capacity.
    [[nodiscard]] DEGITX_API bool add(ConstBuffer data, const Address& to);

    // Room for a datagram of up to `size` bytes, to be written in place and added by commit();
    // empty if there is none. Valid until the next call on the batch. DEGITX_CHECK as for add().
    [[nodiscard]] DEGITX_API MutableBuffer prepare(std::size_t size);
    // Adds the first `size` bytes of the room prepare() gave, for `to`.
    DEGITX_API void commit(std::size_t size, const Address& to);

    void clear() noexcept {
        runs_.clear();
        bytes_ = 0;
        count_ = 0;
        prepared_ = 0;
    }

    // Datagrams waiting to be sent, and their bytes.
    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] std::size_t bytes() const noexcept { return bytes_; }
    [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

private:
    friend struct detail::BatchSender;

    // Datagrams for one address, back to back in the buffer: each `segment` bytes, the last
    // possibly shorter. This is what a kernel can cut up, so it is how they are kept.
    struct Run {
        Address to;
        std::size_t offset = 0;
        std::size_t size = 0;
        std::size_t segment = 0;
        std::size_t count = 0;
    };

    // Forgets what is in front of datagram `datagram` of run `run`.
    DEGITX_API void drop_front(std::size_t run, std::size_t datagram);

    std::size_t capacity_;
    std::unique_ptr<std::byte[]> buffer_;
    std::size_t bytes_ = 0;
    std::size_t count_ = 0;
    std::size_t prepared_ = 0;
    std::vector<Run> runs_;
};

// A datagram of an UdpReceiveBatch: `data` is all of it, writable (to decrypt in place).
struct BatchDatagram : Datagram {
    MutableBuffer data;
};

namespace detail {

// One receive: a datagram, or several of one sender that the kernel merged, each `segment` bytes
// but the last.
struct ReceiveSlot {
    MutableBuffer buffer;
    Datagram datagram;
    std::size_t segment = 0;
};

} // namespace detail

class UdpReceiveBatch {
public:
    static constexpr std::size_t kMaxBuffers = 32;

    // For datagrams of up to `max_datagram` bytes; of a larger one only the front is received
    // (`truncated`). One receive fills at most `buffers` of them (1 to kMaxBuffers), and merged
    // datagrams share one, so a batch can hold more datagrams than it has buffers. The memory is
    // allocated by the first receive: 64 KiB a buffer if the kernel may merge datagrams.
    DEGITX_API explicit UdpReceiveBatch(std::size_t max_datagram,
                                        std::size_t buffers = kMaxBuffers);
    UdpReceiveBatch(const UdpReceiveBatch&) = delete;
    UdpReceiveBatch& operator=(const UdpReceiveBatch&) = delete;
    UdpReceiveBatch(UdpReceiveBatch&&) = delete;
    UdpReceiveBatch& operator=(UdpReceiveBatch&&) = delete;
    ~UdpReceiveBatch() = default;

    class Iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = BatchDatagram;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = BatchDatagram;

        Iterator() noexcept = default;

        [[nodiscard]] BatchDatagram operator*() const noexcept {
            const std::size_t received = slot_->datagram.size;
            BatchDatagram result;
            static_cast<Datagram&>(result) = slot_->datagram;
            result.size = (std::min)(slot_->segment, received - offset_);
            result.data = slot_->buffer.subspan(offset_, result.size);
            // What was cut off is the end of the last one.
            result.truncated = slot_->datagram.truncated && offset_ + result.size == received;
            return result;
        }
        Iterator& operator++() noexcept {
            offset_ += slot_->segment;
            if (offset_ >= slot_->datagram.size) { // an empty datagram too is one
                ++slot_;
                offset_ = 0;
            }
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator before = *this;
            ++*this;
            return before;
        }
        friend bool operator==(const Iterator&, const Iterator&) noexcept = default;

    private:
        friend class UdpReceiveBatch;
        explicit Iterator(const detail::ReceiveSlot* slot) noexcept : slot_(slot) {}

        const detail::ReceiveSlot* slot_ = nullptr;
        std::size_t offset_ = 0;
    };

    [[nodiscard]] Iterator begin() const noexcept { return Iterator(slots_.data()); }
    [[nodiscard]] Iterator end() const noexcept { return Iterator(slots_.data() + filled_); }

    // Datagrams received, merged ones counted one by one.
    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

private:
    friend class UdpSocket;

    // Empties the batch and makes the buffers large enough for what the socket may deliver.
    DEGITX_API std::span<detail::ReceiveSlot> reset(bool merged);
    DEGITX_API void set_filled(std::size_t slots) noexcept;

    std::size_t max_datagram_;
    std::size_t buffer_size_ = 0;
    std::unique_ptr<std::byte[]> storage_;
    std::vector<detail::ReceiveSlot> slots_;
    std::size_t filled_ = 0;
    std::size_t count_ = 0;
};

} // namespace degitx::net
