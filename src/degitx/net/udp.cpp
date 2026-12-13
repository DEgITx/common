#include <degitx/core/assert.hpp>
#include <degitx/net/platform/socket_api.hpp>
#include <degitx/net/udp.hpp>

#include <format>
#include <utility>

namespace degitx::net {

Result<UdpSocket> UdpSocket::bind(async::EventLoop& loop, const Endpoint& endpoint,
                                  const UdpOptions& options) {
    const auto failed = [&endpoint](Error error) {
        return std::move(error).with_context(std::format("binding UDP {}", endpoint));
    };
    Result<async::SocketHandle> opened =
        detail::open_socket(endpoint.address.family(), detail::SocketKind::udp);
    if (!opened) {
        return failed(std::move(opened).error());
    }
    Result<detail::OwnedSocket> socket = detail::OwnedSocket::create(loop, *opened);
    if (!socket) {
        return failed(std::move(socket).error());
    }
    const async::SocketHandle handle = socket->get();
    Status status;
    if (options.reuse_address) {
        status = detail::set_option(handle, detail::SocketOption::reuse_address, 1);
    }
    if (status && options.broadcast) {
        status = detail::set_option(handle, detail::SocketOption::broadcast, 1);
    }
    if (status && endpoint.address.is_v6()) {
        status =
            detail::set_option(handle, detail::SocketOption::v6_only, options.dual_stack ? 0 : 1);
    }
    if (status) {
        status = detail::bind_socket(handle, endpoint);
    }
    if (!status) {
        return failed(std::move(status).error());
    }
    return UdpSocket(std::move(*socket));
}

Result<IoResult> UdpSocket::try_send_to(ConstBuffer data, const Endpoint& to) {
    DEGITX_CHECK_MSG(is_open(), "send on a closed UdpSocket");
    return detail::send_to(socket_.get(), data, to);
}

async::Task<Status> UdpSocket::send_to(ConstBuffer data, Endpoint to) {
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
    Datagram datagram;
    DEGITX_TRY_ASSIGN(
        const IoResult result,
        detail::receive_from(socket_.get(), buffer, datagram.from, datagram.truncated));
    if (result.would_block) {
        return std::optional<Datagram>();
    }
    datagram.size = result.bytes;
    return std::optional<Datagram>(datagram);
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

Result<Endpoint> UdpSocket::local_endpoint() const {
    DEGITX_CHECK_MSG(is_open(), "local_endpoint of a closed UdpSocket");
    return detail::local_endpoint(socket_.get());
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
