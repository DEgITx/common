#include <degitx/core/assert.hpp>
#include <degitx/net/platform/socket_api.hpp>
#include <degitx/net/udp.hpp>
#include <degitx/net/udp_batch.hpp>

#include <format>
#include <span>
#include <utility>

namespace degitx::net {

Result<UdpSocket> UdpSocket::bind(async::EventLoop& loop, const Address& address,
                                  const UdpOptions& options) {
    const auto failed = [&address](Error error) {
        return std::move(error).with_context(std::format("binding UDP {}", address));
    };
    Result<async::SocketHandle> opened =
        detail::open_socket(address.ip.family(), detail::SocketKind::udp);
    if (!opened) {
        return failed(std::move(opened).error());
    }
    Result<detail::OwnedSocket> socket = detail::OwnedSocket::create(loop, *opened);
    if (!socket) {
        return failed(std::move(socket).error());
    }
    const async::SocketHandle handle = socket->get();
    const bool shared = options.share_port && address.port != 0;
    Status status = detail::set_option(
        handle, shared ? detail::SocketOption::share_port : detail::SocketOption::exclusive_address,
        1);
    if (status && options.broadcast) {
        status = detail::set_option(handle, detail::SocketOption::broadcast, 1);
    }
    if (status && address.ip.is_v6()) {
        status =
            detail::set_option(handle, detail::SocketOption::v6_only, options.dual_stack ? 0 : 1);
    }
    if (status) {
        status = detail::bind_socket(handle, address);
    }
    if (status && options.packet_info) {
        status = detail::enable_packet_info(handle, address.ip.family(), options.dual_stack);
    }
    if (!status) {
        return failed(std::move(status).error());
    }
    UdpSocket bound(std::move(*socket), address.ip.family(), options.packet_info);
    if (options.offload) {
        bound.offload_ = detail::enable_offload(handle);
    }
    return bound;
}

Result<IoResult> UdpSocket::try_send_to(ConstBuffer data, const Address& to) {
    DEGITX_CHECK_MSG(is_open(), "send on a closed UdpSocket");
    return detail::send_to(socket_.get(), family_, data, to);
}

async::Task<Status> UdpSocket::send_to(ConstBuffer data, Address to) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const IoResult result, try_send_to(data, to));
        if (!result.would_block) {
            co_return Status();
        }
        DEGITX_CO_TRY(co_await socket_.readiness().writable());
    }
}

Result<std::optional<Datagram>> UdpSocket::try_receive_from(MutableBuffer buffer) {
    DEGITX_CHECK_MSG(is_open(), "receive on a closed UdpSocket");
    DEGITX_CHECK_MSG(!offload_.merged_receive,
                     "this UdpSocket merges datagrams: receive into a UdpReceiveBatch");
    detail::ReceiveSlot slot;
    slot.buffer = buffer;
    DEGITX_TRY_ASSIGN(const std::size_t received,
                      detail::receive_messages(socket_.get(), {&slot, 1}, packet_info_));
    if (received == 0) {
        return std::optional<Datagram>();
    }
    return std::optional<Datagram>(slot.datagram);
}

async::Task<Result<Datagram>> UdpSocket::receive_from(MutableBuffer buffer) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::optional<Datagram> datagram, try_receive_from(buffer));
        if (datagram) {
            co_return *datagram;
        }
        DEGITX_CO_TRY(co_await socket_.readiness().readable());
    }
}

UdpSendResult UdpSocket::try_send(UdpSendBatch& batch) {
    DEGITX_CHECK_MSG(is_open(), "send on a closed UdpSocket");
    return detail::BatchSender::send(
        batch, offload_, [this](std::span<const detail::OutgoingMessage> messages) {
            return detail::send_messages(socket_.get(), family_, messages);
        });
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): outlives the task
async::Task<Result<UdpSendResult>> UdpSocket::send(UdpSendBatch& batch) {
    UdpSendResult total;
    while (true) {
        UdpSendResult result = try_send(batch);
        if (total.refused == 0) {
            total.error = std::move(result.error);
        }
        total.sent += result.sent;
        total.refused += result.refused;
        if (!result.would_block) {
            co_return total;
        }
        DEGITX_CO_TRY(co_await socket_.readiness().writable());
    }
}

Result<bool> UdpSocket::try_receive(UdpReceiveBatch& batch) {
    DEGITX_CHECK_MSG(is_open(), "receive on a closed UdpSocket");
    const std::span<detail::ReceiveSlot> slots = batch.reset(offload_.merged_receive);
    DEGITX_TRY_ASSIGN(
        const std::size_t received,
        detail::receive_messages(socket_.get(), slots, packet_info_ || offload_.merged_receive));
    batch.set_filled(received);
    return received > 0;
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): outlives the task
async::Task<Status> UdpSocket::receive(UdpReceiveBatch& batch) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const bool received, try_receive(batch));
        if (received) {
            co_return Status();
        }
        DEGITX_CO_TRY(co_await socket_.readiness().readable());
    }
}

Status UdpSocket::check_group(const IpAddress& group) const {
    DEGITX_CHECK_MSG(is_open(), "multicast on a closed UdpSocket");
    if (!group.is_multicast() || group.family() != family_) {
        return Error(Errc::invalid_argument,
                     std::format("{} is not an {} multicast address", group,
                                 family_ == IpFamily::v4 ? "IPv4" : "IPv6"));
    }
    return {};
}

Status UdpSocket::join_group(const IpAddress& group, std::uint32_t interface_index) {
    DEGITX_TRY(check_group(group));
    Status joined = detail::join_group(socket_.get(), group, interface_index);
    if (!joined) {
        return std::move(joined).error().with_context(
            std::format("joining {} on interface {}", group, interface_index));
    }
    return {};
}

Status UdpSocket::leave_group(const IpAddress& group, std::uint32_t interface_index) {
    DEGITX_TRY(check_group(group));
    Status left = detail::leave_group(socket_.get(), group, interface_index);
    if (!left) {
        return std::move(left).error().with_context(
            std::format("leaving {} on interface {}", group, interface_index));
    }
    return {};
}

Status UdpSocket::set_multicast_interface(std::uint32_t interface_index) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed UdpSocket");
    return detail::set_multicast_interface(socket_.get(), family_, interface_index);
}

Status UdpSocket::set_multicast_hops(int hops) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed UdpSocket");
    return detail::set_option(socket_.get(),
                              family_ == IpFamily::v4 ? detail::SocketOption::multicast_hops_v4
                                                      : detail::SocketOption::multicast_hops_v6,
                              hops);
}

Status UdpSocket::set_multicast_loopback(bool on) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed UdpSocket");
    return detail::set_option(socket_.get(),
                              family_ == IpFamily::v4 ? detail::SocketOption::multicast_loop_v4
                                                      : detail::SocketOption::multicast_loop_v6,
                              on ? 1 : 0);
}

Result<Address> UdpSocket::local_address() const {
    DEGITX_CHECK_MSG(is_open(), "local_address of a closed UdpSocket");
    return detail::local_address(socket_.get());
}

Status UdpSocket::set_receive_buffer_size(int bytes) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed UdpSocket");
    return detail::set_option(socket_.get(), detail::SocketOption::receive_buffer, bytes);
}

Status UdpSocket::set_send_buffer_size(int bytes) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed UdpSocket");
    return detail::set_option(socket_.get(), detail::SocketOption::send_buffer, bytes);
}

} // namespace degitx::net
