#pragma once

// UdpSocket: datagrams.
//
//   DEGITX_CO_TRY_ASSIGN(net::UdpSocket socket,
//                        net::UdpSocket::bind(loop, {net::IpAddress::any(net::IpFamily::v4), 0}));
//   DEGITX_CO_TRY(co_await socket.send_to(query, server));
//   std::array<std::byte, 1500> buffer;
//   DEGITX_CO_TRY_ASSIGN(net::Datagram datagram, co_await socket.receive_from(buffer));
//   // datagram.size bytes from datagram.from; datagram.truncated if it did not fit
//
// Like the TCP sockets: non-blocking, one loop, used from its thread; task operations are
// cancellable, try_ operations never wait. One task may receive while another sends. Callback
// code uses watch() and the try_ operations.
//
// On Windows an ICMP "port unreachable" for an earlier datagram does not fail later receives
// (SIO_UDP_CONNRESET is off), so every OS behaves the same.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/address.hpp>
#include <degitx/net/detail/owned_socket.hpp>
#include <degitx/net/io.hpp>

#include <cstddef>
#include <optional>

namespace degitx::net {

// A received datagram: `size` bytes at the front of the buffer, sent from `from`.
struct Datagram {
    std::size_t size = 0;
    Address from;
    // The datagram was larger than the buffer; its tail is lost.
    bool truncated = false;
};

struct UdpOptions {
    // For an IPv6 address: also send and receive IPv4 (peers appear IPv4-mapped).
    bool dual_stack = false;
    // SO_BROADCAST: allow sending to broadcast addresses.
    bool broadcast = false;
    // SO_REUSEADDR (POSIX): let several sockets bind the same address (multicast receivers).
    // Ignored on Windows, where it would let any process take the port.
    bool reuse_address = false;
};

class UdpSocket {
public:
    // Not open.
    UdpSocket() noexcept = default;

    // Binds `address` (port 0: any free port, see local_address()); waits run on `loop`.
    [[nodiscard]] DEGITX_API static Result<UdpSocket>
    bind(async::EventLoop& loop, const Address& address, const UdpOptions& options = {});

    // Sends one datagram, waiting if the send buffer is full. A datagram is sent whole or not
    // at all; a too large one is an OS error.
    [[nodiscard]] DEGITX_API async::Task<Status> send_to(ConstBuffer data, Address to);
    [[nodiscard]] DEGITX_API Result<IoResult> try_send_to(ConstBuffer data, const Address& to);

    // Receives one datagram, waiting for it.
    [[nodiscard]] DEGITX_API async::Task<Result<Datagram>> receive_from(MutableBuffer buffer);
    // A pending datagram, nullopt if there is none.
    [[nodiscard]] DEGITX_API Result<std::optional<Datagram>> try_receive_from(MutableBuffer buffer);

    // Callbacks instead of tasks: see TcpSocket::watch.
    [[nodiscard]] Status watch(async::Interest interest, async::EventLoop::IoCallback callback) {
        return socket_.watch(interest, std::move(callback));
    }
    [[nodiscard]] Status set_interest(async::Interest interest) {
        return socket_.set_interest(interest);
    }
    void unwatch() noexcept { socket_.unwatch(); }

    [[nodiscard]] DEGITX_API Result<Address> local_address() const;
    [[nodiscard]] DEGITX_API Status set_receive_buffer_size(int bytes);
    [[nodiscard]] DEGITX_API Status set_send_buffer_size(int bytes);

    [[nodiscard]] bool is_open() const noexcept { return socket_.is_open(); }
    [[nodiscard]] async::SocketHandle native_handle() const noexcept { return socket_.get(); }
    [[nodiscard]] async::EventLoop* loop() const noexcept { return socket_.loop(); }
    void close() noexcept { socket_.close(); }

private:
    explicit UdpSocket(detail::OwnedSocket socket) noexcept : socket_(std::move(socket)) {}

    detail::OwnedSocket socket_;
};

} // namespace degitx::net
