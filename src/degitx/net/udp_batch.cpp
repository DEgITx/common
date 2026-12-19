#include <degitx/core/assert.hpp>
#include <degitx/net/platform/socket_api.hpp>
#include <degitx/net/udp_batch.hpp>

#include <array>
#include <cstring>
#include <format>
#include <utility>

namespace degitx::net {
namespace {

// The most one segmented send may carry: Linux's UDP_MAX_SEGMENTS, the smallest limit of any
// kernel, and a size that stays under the largest IP packet with room for the headers.
constexpr std::size_t kMaxRunDatagrams = 64;
constexpr std::size_t kMaxRunBytes = std::size_t{63} * 1024;

// The most datagrams a kernel merges are a full IP packet of them.
constexpr std::size_t kMergedBufferSize = 65535;

} // namespace

// --- UdpSendBatch ----------------------------------------------------------------------------

UdpSendBatch::UdpSendBatch(std::size_t capacity)
    : capacity_(capacity), buffer_(std::make_unique_for_overwrite<std::byte[]>(capacity)) {}

bool UdpSendBatch::add(ConstBuffer data, const Address& to) {
    if (data.size() > capacity_ - bytes_) {
        DEGITX_CHECK_MSG(data.size() <= capacity_, "a datagram larger than its UdpSendBatch");
        return false;
    }
    const MutableBuffer room = prepare(data.size());
    if (!data.empty()) {
        std::memcpy(room.data(), data.data(), data.size());
    }
    commit(data.size(), to);
    return true;
}

MutableBuffer UdpSendBatch::prepare(std::size_t size) {
    DEGITX_CHECK_MSG(size <= capacity_, "a datagram larger than its UdpSendBatch");
    prepared_ = size <= capacity_ - bytes_ ? size : 0;
    return {buffer_.get() + bytes_, prepared_};
}

void UdpSendBatch::commit(std::size_t size, const Address& to) {
    DEGITX_CHECK_MSG(size <= prepared_, "commit of more than prepare() gave");
    prepared_ = 0;
    Run* last = runs_.empty() ? nullptr : &runs_.back();
    // A run goes on while its datagrams are equally large, and one that is shorter ends it. An
    // empty one has nothing to cut, so it stands alone.
    const bool joins = last != nullptr && size > 0 && size <= last->segment &&
                       last->size == last->count * last->segment &&
                       last->count < kMaxRunDatagrams && last->size + size <= kMaxRunBytes &&
                       last->to == to;
    if (joins) {
        last->size += size;
        ++last->count;
    } else {
        runs_.push_back({.to = to, .offset = bytes_, .size = size, .segment = size, .count = 1});
    }
    bytes_ += size;
    ++count_;
}

void UdpSendBatch::drop_front(std::size_t run, std::size_t datagram) {
    if (run == runs_.size()) {
        clear();
        return;
    }
    for (std::size_t i = 0; i < run; ++i) {
        count_ -= runs_[i].count;
    }
    runs_.erase(runs_.begin(), runs_.begin() + static_cast<std::ptrdiff_t>(run));
    Run& first = runs_.front();
    const std::size_t sent = datagram * first.segment;
    first.offset += sent;
    first.size -= sent;
    first.count -= datagram;
    count_ -= datagram;

    const std::size_t gap = first.offset;
    bytes_ -= gap;
    std::memmove(buffer_.get(), buffer_.get() + gap, bytes_);
    for (Run& kept : runs_) {
        kept.offset -= gap;
    }
}

UdpSendResult detail::BatchSender::send(UdpSendBatch& batch, UdpOffload& offload,
                                        SendFunction send_messages) {
    const std::vector<UdpSendBatch::Run>& runs = batch.runs_;
    UdpSendResult result;
    // Where the next datagram to send is, and the run the kernel would not cut up, if any.
    std::size_t run = 0;
    std::size_t datagram = 0;
    std::size_t uncut_run = runs.size();
    const auto advance = [&](std::size_t datagrams) {
        datagram += datagrams;
        if (datagram == runs[run].count) {
            ++run;
            datagram = 0;
        }
    };
    std::array<detail::OutgoingMessage, detail::kMaxSendMessages> messages;
    while (run < runs.size()) {
        std::size_t count = 0;
        for (std::size_t r = run, first = datagram; r < runs.size() && count < messages.size();) {
            const UdpSendBatch::Run& source = runs[r];
            const std::size_t left = source.count - first;
            const bool segments = offload.segmented_send && left > 1 && r != uncut_run;
            const std::size_t taken = segments ? left : 1;
            const std::size_t start = first * source.segment;
            messages[count++] = {
                .data = {batch.buffer_.get() + source.offset + start,
                         std::min(taken * source.segment, source.size - start)},
                .to = &source.to,
                .segment = segments ? static_cast<std::uint32_t>(source.segment) : 0,
                .datagrams = static_cast<std::uint32_t>(taken),
            };
            first += taken;
            if (first == source.count) {
                ++r;
                first = 0;
            }
        }
        const detail::SendOutcome outcome = send_messages(std::span(messages).first(count));
        for (std::size_t i = 0; i < outcome.sent; ++i) {
            result.sent += messages[i].datagrams;
            advance(messages[i].datagrams);
        }
        switch (outcome.failure) {
        case detail::SendFailure::none:
            break;
        case detail::SendFailure::would_block:
            result.would_block = true;
            batch.drop_front(run, datagram);
            return result;
        case detail::SendFailure::refused:
            if (result.refused == 0) {
                result.error = detail::send_error(outcome.error)
                                   .with_context(std::format("sending to {}", runs[run].to));
            }
            result.refused += messages[outcome.sent].datagrams;
            advance(messages[outcome.sent].datagrams);
            break;
        // The same datagrams go again, one by one. Dropped, they would be dozens of losses in a
        // row, which a congestion control takes for a path that broke down.
        case detail::SendFailure::message_not_cut:
            uncut_run = run;
            break;
        case detail::SendFailure::segments_not_taken:
            offload.segmented_send = false;
            break;
        }
    }
    batch.clear();
    return result;
}

// --- UdpReceiveBatch -------------------------------------------------------------------------

UdpReceiveBatch::UdpReceiveBatch(std::size_t max_datagram, std::size_t buffers)
    : max_datagram_(max_datagram), slots_(buffers) {
    DEGITX_CHECK_MSG(max_datagram > 0, "an UdpReceiveBatch for empty datagrams");
    DEGITX_CHECK_MSG(buffers > 0 && buffers <= kMaxBuffers, "UdpReceiveBatch buffers");
}

std::span<detail::ReceiveSlot> UdpReceiveBatch::reset(bool merged) {
    filled_ = 0;
    count_ = 0;
    const std::size_t needed = merged ? std::max(kMergedBufferSize, max_datagram_) : max_datagram_;
    if (buffer_size_ < needed) {
        // Never zeroed: a page of it costs memory only once something was received into it.
        storage_ = std::make_unique_for_overwrite<std::byte[]>(needed * slots_.size());
        buffer_size_ = needed;
        for (std::size_t i = 0; i < slots_.size(); ++i) {
            slots_[i].buffer = {storage_.get() + (i * needed), needed};
        }
    }
    return slots_;
}

void UdpReceiveBatch::set_filled(std::size_t slots) noexcept {
    filled_ = slots;
    for (std::size_t i = 0; i < slots; ++i) {
        const detail::ReceiveSlot& slot = slots_[i];
        // An empty datagram has no segments, yet it is one.
        count_ +=
            slot.datagram.size == 0 ? 1 : (slot.datagram.size + slot.segment - 1) / slot.segment;
    }
}

} // namespace degitx::net
