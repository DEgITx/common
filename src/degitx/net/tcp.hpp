#pragma once

// TCP: TcpSocket (a connection) and TcpListener.
//
//   const net::Endpoint any{net::IpAddress::any(net::IpFamily::v4), 8080};
//   DEGITX_CO_TRY_ASSIGN(net::TcpListener listener, net::TcpListener::listen(loop, any));
//   DEGITX_CO_TRY_ASSIGN(net::TcpSocket client, co_await listener.accept());
//
//   DEGITX_CO_TRY_ASSIGN(net::TcpSocket socket, co_await net::TcpSocket::connect(endpoint));
//   DEGITX_CO_TRY(co_await socket.write_all("ping"));
//   DEGITX_CO_TRY_ASSIGN(std::size_t n, co_await socket.read_some(buffer));   // 0: end of stream
//
// Sockets are non-blocking, belong to one event loop (the loop of the task that connected or of
// the listener) and are used from that loop's thread only. The task operations wait through
// async::Readiness, so they are cancellable (Errc::cancelled) and take a time limit with
// async::with_timeout; the try_ operations never wait and suit callback code. One task may read
// while another writes; two reads (or two writes) at once are a checked failure.
//
// Operations that return a Task refer to the socket and to the buffers passed: both must outlive
// the task (await it at once). An operation that fails or is cancelled part-way has transferred
// an unknown part of the data; write_all(SendBuffer&) keeps what was not sent in the buffer.
//
// Errors are OS errors with their Errc category (connection_refused, connection_reset,
// timed_out, ...); the end of the stream is not an error (read_some returns 0). Closing a socket
// (or destroying it) needs no task waiting on it.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/detail/owned_socket.hpp>
#include <degitx/net/endpoint.hpp>
#include <degitx/net/io.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/send_buffer.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace degitx::net {

class TcpSocket {
public:
    // What read_some(ReceiveBuffer&) prepares by default.
    static constexpr std::size_t kReadChunk = std::size_t{16} * 1024;

    // Not open.
    TcpSocket() noexcept = default;

    // Takes a connected socket (made non-blocking) and prepares waits on `loop`. The socket is
    // closed if this fails.
    [[nodiscard]] DEGITX_API static Result<TcpSocket> adopt(async::EventLoop& loop,
                                                            async::SocketHandle socket);

    // Connects to `endpoint` on the task's loop. Cancellable; with_timeout bounds it (an
    // unreachable host otherwise takes the OS's connect timeout, minutes on some systems). To
    // connect by name or to several addresses, use net::connect().
    [[nodiscard]] DEGITX_API static async::Task<Result<TcpSocket>> connect(Endpoint endpoint);

    [[nodiscard]] bool is_open() const noexcept { return socket_.is_open(); }
    [[nodiscard]] async::SocketHandle native_handle() const noexcept { return socket_.get(); }
    // The loop the socket belongs to (null if not open).
    [[nodiscard]] async::EventLoop* loop() const noexcept { return socket_.loop(); }

    // --- Reading --------------------------------------------------------------------------

    // Reads what is available (at least one byte), waiting for it if there is none. 0: the
    // peer ended the stream (or `buffer` is empty).
    [[nodiscard]] DEGITX_API async::Task<Result<std::size_t>> read_some(MutableBuffer buffer);
    // Reads into the free space of `buffer` (prepare(min_space), then commit).
    [[nodiscard]] DEGITX_API async::Task<Result<std::size_t>>
    read_some(ReceiveBuffer& buffer, std::size_t min_space = kReadChunk);
    // Reads exactly buffer.size() bytes; Errc::closed if the stream ends first.
    [[nodiscard]] DEGITX_API async::Task<Status> read_exact(MutableBuffer buffer);
    // Reads without waiting.
    [[nodiscard]] DEGITX_API Result<IoResult> try_read_some(MutableBuffer buffer);

    // --- Writing --------------------------------------------------------------------------

    // Writes everything, waiting for the send buffer when it is full.
    [[nodiscard]] DEGITX_API async::Task<Status> write_all(ConstBuffer data);
    [[nodiscard]] DEGITX_API async::Task<Status> write_all(std::string_view text);
    // Writes the buffers in order with vectored calls.
    [[nodiscard]] DEGITX_API async::Task<Status> write_all(std::span<const ConstBuffer> buffers);
    // Writes and drains `buffer` (what is sent is popped from it).
    [[nodiscard]] DEGITX_API async::Task<Status> write_all(SendBuffer& buffer);
    // Writes what fits now (at least one byte), waiting until something fits.
    [[nodiscard]] DEGITX_API async::Task<Result<std::size_t>> write_some(ConstBuffer data);
    // Writes without waiting.
    [[nodiscard]] DEGITX_API Result<IoResult> try_write_some(ConstBuffer data);
    [[nodiscard]] DEGITX_API Result<IoResult>
    try_write_vectored(std::span<const ConstBuffer> buffers);

    // --- Connection -----------------------------------------------------------------------

    // Ends the outgoing stream (the peer reads its end); reading goes on.
    [[nodiscard]] DEGITX_API Status shutdown_write();
    // Closes the socket; the OS still delivers what was written (a graceful close).
    void close() noexcept { socket_.close(); }
    // Closes with a reset: unsent data is dropped and the peer sees connection_reset.
    DEGITX_API void close_with_reset() noexcept;

    [[nodiscard]] DEGITX_API Result<Endpoint> local_endpoint() const;
    [[nodiscard]] DEGITX_API Result<Endpoint> peer_endpoint() const;

    // TCP_NODELAY: send small writes at once instead of coalescing them (Nagle).
    [[nodiscard]] DEGITX_API Status set_no_delay(bool enabled);
    // SO_KEEPALIVE with the OS's timing.
    [[nodiscard]] DEGITX_API Status set_keep_alive(bool enabled);
    // SO_RCVBUF / SO_SNDBUF: the OS may round or cap the value.
    [[nodiscard]] DEGITX_API Status set_receive_buffer_size(int bytes);
    [[nodiscard]] DEGITX_API Status set_send_buffer_size(int bytes);

private:
    friend class TcpListener;

    explicit TcpSocket(detail::OwnedSocket socket) noexcept : socket_(std::move(socket)) {}

    detail::OwnedSocket socket_;
};

struct ListenOptions {
    // Pending connections the OS queues before accept().
    int backlog = 128;
    // For an IPv6 address: also accept IPv4 connections (peers appear IPv4-mapped). Off by
    // default, the same on every OS.
    bool dual_stack = false;
};

class TcpListener {
public:
    // Not open.
    TcpListener() noexcept = default;

    // Binds `endpoint` (port 0: any free port, see local_endpoint()) and listens; waits run on
    // `loop`. On POSIX the address is reusable while old connections linger in TIME_WAIT; on
    // Windows it is bound exclusively. Errc::address_in_use if taken.
    [[nodiscard]] DEGITX_API static Result<TcpListener>
    listen(async::EventLoop& loop, const Endpoint& endpoint, const ListenOptions& options = {});

    // The next connection, waiting for one. The socket belongs to the listener's loop.
    [[nodiscard]] DEGITX_API async::Task<Result<TcpSocket>> accept();
    // The next pending connection, nullopt if there is none.
    [[nodiscard]] DEGITX_API Result<std::optional<TcpSocket>> try_accept();

    [[nodiscard]] DEGITX_API Result<Endpoint> local_endpoint() const;

    [[nodiscard]] bool is_open() const noexcept { return socket_.is_open(); }
    [[nodiscard]] async::SocketHandle native_handle() const noexcept { return socket_.get(); }
    [[nodiscard]] async::EventLoop* loop() const noexcept { return socket_.loop(); }
    void close() noexcept { socket_.close(); }

private:
    explicit TcpListener(detail::OwnedSocket socket) noexcept : socket_(std::move(socket)) {}

    detail::OwnedSocket socket_;
};

} // namespace degitx::net
