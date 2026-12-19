#pragma once

// The OS socket calls behind TcpSocket, TcpListener and UdpSocket (private; no OS headers).
// Implemented by socket_windows.cpp and socket_posix.cpp. Every socket is non-blocking, not
// inherited by child processes, and never raises SIGPIPE. Failures are OS errors (Error with
// the native code); "would block" is IoResult::blocked() or kInvalidSocket from accept.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/address.hpp>
#include <degitx/net/io.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace degitx::net::detail {

using async::kInvalidSocket;
using async::SocketHandle;

enum class SocketKind : std::uint8_t {
    tcp,
    udp,
};

enum class SocketOption : std::uint8_t {
    no_delay,          // TCP_NODELAY
    keep_alive,        // SO_KEEPALIVE
    reuse_address,     // SO_REUSEADDR (POSIX listeners: rebinding past TIME_WAIT)
    exclusive_address, // SO_EXCLUSIVEADDRUSE (Windows listeners: no port hijacking)
    v6_only,           // IPV6_V6ONLY
    broadcast,         // SO_BROADCAST
    receive_buffer,    // SO_RCVBUF
    send_buffer,       // SO_SNDBUF
    unsent_limit,      // TCP_NOTSENT_LOWAT (not on Windows)
    linger_reset,      // SO_LINGER {1, 0}: close() resets instead of a graceful shutdown
};

[[nodiscard]] Result<SocketHandle> open_socket(IpFamily family, SocketKind kind);
void close_socket(SocketHandle socket) noexcept;

[[nodiscard]] Status set_option(SocketHandle socket, SocketOption option, int value);
[[nodiscard]] Result<int> get_option(SocketHandle socket, SocketOption option);

[[nodiscard]] Status bind_socket(SocketHandle socket, const Address& address);
[[nodiscard]] Status listen_socket(SocketHandle socket, int backlog);
// Starts connecting. The socket is writable when the attempt ends (at once if it already has);
// then connect_result() tells how, from the events reported and the socket itself.
[[nodiscard]] Status connect_socket(SocketHandle socket, const Address& address);
[[nodiscard]] Status connect_result(SocketHandle socket, async::IoEvents events);
// An accepted socket (non-blocking), or kInvalidSocket if none is pending.
[[nodiscard]] Result<SocketHandle> accept_socket(SocketHandle listener);

[[nodiscard]] Result<IoResult> receive(SocketHandle socket, MutableBuffer buffer);
[[nodiscard]] Result<IoResult> send(SocketHandle socket, ConstBuffer data);
// At most kMaxIoBuffers buffers are passed on.
[[nodiscard]] Result<IoResult> send_vectored(SocketHandle socket,
                                             std::span<const ConstBuffer> buffers);
[[nodiscard]] Result<IoResult> send_to(SocketHandle socket, ConstBuffer data, const Address& to);
// `truncated`: the datagram was larger than the buffer (its tail is lost).
[[nodiscard]] Result<IoResult> receive_from(SocketHandle socket, MutableBuffer buffer,
                                            Address& from, bool& truncated);
[[nodiscard]] Status shutdown_send(SocketHandle socket);

[[nodiscard]] Result<Address> local_address(SocketHandle socket);
[[nodiscard]] Result<Address> peer_address(SocketHandle socket);

// getaddrinfo (GetAddrInfoW on Windows): the addresses of `host`, without duplicates.
[[nodiscard]] Result<std::vector<IpAddress>> os_resolve(const std::string& host,
                                                        std::optional<IpFamily> family);
// Removes repeated addresses, keeping the first of each (and the order).
void remove_duplicates(std::vector<IpAddress>& addresses);

// WSAStartup once per process on Windows (never undone: sockets may live until exit); nothing
// elsewhere.
[[nodiscard]] Status init_sockets();

} // namespace degitx::net::detail
