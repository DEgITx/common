// BSD sockets on Linux, Android and Apple platforms.

#include <degitx/core/assert.hpp>
#include <degitx/net/platform/native.hpp>
#include <degitx/net/platform/socket_api.hpp>

#include <fcntl.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>

namespace degitx::net::detail {
namespace {

// Linux and Android suppress SIGPIPE per call; Apple platforms per socket (SO_NOSIGPIPE).
#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

#if defined(__linux__)
#define DEGITX_NET_HAS_SOCK_FLAGS 1 // SOCK_NONBLOCK | SOCK_CLOEXEC, accept4
#else
#define DEGITX_NET_HAS_SOCK_FLAGS 0
#endif

[[nodiscard]] NativeSocket native(SocketHandle socket) noexcept {
    return static_cast<NativeSocket>(socket);
}

[[nodiscard]] SocketHandle handle(NativeSocket socket) noexcept {
    return static_cast<SocketHandle>(socket);
}

[[nodiscard]] bool would_block(int error) noexcept {
#if EAGAIN == EWOULDBLOCK
    return error == EAGAIN; // GCC -Wlogical-op rejects comparing with the same value twice
#else
    return error == EAGAIN || error == EWOULDBLOCK;
#endif
}

[[nodiscard]] Error os_error(const char* what) {
    return Error::from_errno(errno).with_context(what);
}

#if !DEGITX_NET_HAS_SOCK_FLAGS
// Non-blocking, close-on-exec and (Apple) no SIGPIPE, for platforms without socket flags.
[[nodiscard]] Status prepare_socket(NativeSocket socket) {
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
    const int flags = ::fcntl(socket, F_GETFL);
    if (flags < 0 || ::fcntl(socket, F_SETFL, flags | O_NONBLOCK) != 0 ||
        ::fcntl(socket, F_SETFD, FD_CLOEXEC) != 0) {
        return os_error("fcntl");
    }
    // NOLINTEND(cppcoreguidelines-pro-type-vararg)
#if defined(SO_NOSIGPIPE)
    const int one = 1;
    if (::setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) != 0) {
        return os_error("setsockopt(SO_NOSIGPIPE)");
    }
#endif
    return {};
}
#endif

struct OptionName {
    int level;
    int name;
};

[[nodiscard]] OptionName option_name(SocketOption option) noexcept {
    switch (option) {
    case SocketOption::no_delay:
        return {.level = IPPROTO_TCP, .name = TCP_NODELAY};
    case SocketOption::keep_alive:
        return {.level = SOL_SOCKET, .name = SO_KEEPALIVE};
    case SocketOption::reuse_address:
        return {.level = SOL_SOCKET, .name = SO_REUSEADDR};
    case SocketOption::exclusive_address:
        return {.level = -1, .name = -1}; // Windows only
    case SocketOption::v6_only:
        return {.level = IPPROTO_IPV6, .name = IPV6_V6ONLY};
    case SocketOption::broadcast:
        return {.level = SOL_SOCKET, .name = SO_BROADCAST};
    case SocketOption::receive_buffer:
        return {.level = SOL_SOCKET, .name = SO_RCVBUF};
    case SocketOption::send_buffer:
        return {.level = SOL_SOCKET, .name = SO_SNDBUF};
    case SocketOption::linger_reset:
        return {.level = SOL_SOCKET, .name = SO_LINGER};
    }
    DEGITX_UNREACHABLE();
}

} // namespace

Status init_sockets() {
    return {};
}

Result<SocketHandle> open_socket(IpFamily family, SocketKind kind) {
    const int type = kind == SocketKind::tcp ? SOCK_STREAM : SOCK_DGRAM;
    const int protocol = kind == SocketKind::tcp ? IPPROTO_TCP : IPPROTO_UDP;
#if DEGITX_NET_HAS_SOCK_FLAGS
    const NativeSocket socket =
        ::socket(native_family(family), type | SOCK_NONBLOCK | SOCK_CLOEXEC, protocol);
    if (socket < 0) {
        return os_error("socket");
    }
#else
    const NativeSocket socket = ::socket(native_family(family), type, protocol);
    if (socket < 0) {
        return os_error("socket");
    }
    if (Status prepared = prepare_socket(socket); !prepared) {
        ::close(socket);
        return prepared.error();
    }
#endif
    return handle(socket);
}

void close_socket(SocketHandle socket) noexcept {
    if (socket != kInvalidSocket) {
        // Not retried on EINTR: the descriptor is released either way (POSIX leaves it
        // unspecified, Linux and Apple release it), and a retry could close a reused number.
        ::close(native(socket));
    }
}

Status set_option(SocketHandle socket, SocketOption option, int value) {
    const OptionName name = option_name(option);
    if (name.level < 0) {
        return {}; // not applicable here
    }
    int result = 0;
    if (option == SocketOption::linger_reset) {
        linger setting{};
        setting.l_onoff = value != 0 ? 1 : 0;
        setting.l_linger = 0;
        result = ::setsockopt(native(socket), name.level, name.name, &setting, sizeof(setting));
    } else {
        result = ::setsockopt(native(socket), name.level, name.name, &value, sizeof(value));
    }
    if (result != 0) {
        return os_error("setsockopt");
    }
    return {};
}

Result<int> get_option(SocketHandle socket, SocketOption option) {
    const OptionName name = option_name(option);
    if (name.level < 0) {
        return 0;
    }
    if (option == SocketOption::linger_reset) {
        linger setting{};
        socklen_t length = sizeof(setting);
        if (::getsockopt(native(socket), name.level, name.name, &setting, &length) != 0) {
            return os_error("getsockopt");
        }
        return setting.l_onoff != 0 && setting.l_linger == 0 ? 1 : 0;
    }
    int value = 0;
    socklen_t length = sizeof(value);
    if (::getsockopt(native(socket), name.level, name.name, &value, &length) != 0) {
        return os_error("getsockopt");
    }
    return value;
}

Status bind_socket(SocketHandle socket, const Endpoint& endpoint) {
    const SockAddr address = to_sockaddr(endpoint);
    if (::bind(native(socket), address.get(), address.length) != 0) {
        return os_error("bind");
    }
    return {};
}

Status listen_socket(SocketHandle socket, int backlog) {
    if (::listen(native(socket), backlog) != 0) {
        return os_error("listen");
    }
    return {};
}

Result<bool> connect_socket(SocketHandle socket, const Endpoint& endpoint) {
    const SockAddr address = to_sockaddr(endpoint);
    if (::connect(native(socket), address.get(), address.length) == 0) {
        return true;
    }
    // EINTR: the connect goes on asynchronously, like EINPROGRESS.
    if (errno == EINPROGRESS || errno == EINTR) {
        return false;
    }
    return os_error("connect");
}

Status connect_error(SocketHandle socket) {
    int error = 0;
    socklen_t length = sizeof(error);
    if (::getsockopt(native(socket), SOL_SOCKET, SO_ERROR, &error, &length) != 0) {
        return os_error("getsockopt(SO_ERROR)");
    }
    if (error != 0) {
        return Error::from_errno(error).with_context("connect");
    }
    return {};
}

Result<SocketHandle> accept_socket(SocketHandle listener) {
    while (true) {
#if DEGITX_NET_HAS_SOCK_FLAGS
        const NativeSocket socket =
            ::accept4(native(listener), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
        const NativeSocket socket = ::accept(native(listener), nullptr, nullptr);
#endif
        if (socket >= 0) {
#if !DEGITX_NET_HAS_SOCK_FLAGS
            if (Status prepared = prepare_socket(socket); !prepared) {
                ::close(socket);
                return prepared.error();
            }
#endif
            return handle(socket);
        }
        const int error = errno;
        if (would_block(error)) {
            return kInvalidSocket;
        }
        // A connection that was reset before it was accepted is not the listener's failure.
        if (error == EINTR || error == ECONNABORTED || error == EPROTO) {
            continue;
        }
        return Error::from_errno(error).with_context("accept");
    }
}

Result<IoResult> receive(SocketHandle socket, MutableBuffer buffer) {
    while (true) {
        const ssize_t received = ::recv(native(socket), buffer.data(), buffer.size(), 0);
        if (received >= 0) {
            return IoResult::done(static_cast<std::size_t>(received));
        }
        if (would_block(errno)) {
            return IoResult::blocked();
        }
        if (errno != EINTR) {
            return os_error("recv");
        }
    }
}

Result<IoResult> send(SocketHandle socket, ConstBuffer data) {
    while (true) {
        const ssize_t sent = ::send(native(socket), data.data(), data.size(), kSendFlags);
        if (sent >= 0) {
            return IoResult::done(static_cast<std::size_t>(sent));
        }
        if (would_block(errno)) {
            return IoResult::blocked();
        }
        if (errno != EINTR) {
            return os_error("send");
        }
    }
}

Result<IoResult> send_vectored(SocketHandle socket, std::span<const ConstBuffer> buffers) {
    // sendmsg rejects more than IOV_MAX buffers (EINVAL); the rest goes in the next call.
    std::size_t count = std::min(buffers.size(), kMaxIoBuffers);
#if defined(IOV_MAX)
    count = std::min<std::size_t>(count, IOV_MAX);
#endif
    std::array<iovec, kMaxIoBuffers> vectors{};
    for (std::size_t i = 0; i < count; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        vectors[i].iov_base = const_cast<std::byte*>(buffers[i].data());
        vectors[i].iov_len = buffers[i].size();
    }
    msghdr message{};
    message.msg_iov = vectors.data();
    message.msg_iovlen = static_cast<decltype(message.msg_iovlen)>(count);
    while (true) {
        const ssize_t sent = ::sendmsg(native(socket), &message, kSendFlags);
        if (sent >= 0) {
            return IoResult::done(static_cast<std::size_t>(sent));
        }
        if (would_block(errno)) {
            return IoResult::blocked();
        }
        if (errno != EINTR) {
            return os_error("sendmsg");
        }
    }
}

Result<IoResult> send_to(SocketHandle socket, ConstBuffer data, const Endpoint& to) {
    const SockAddr address = to_sockaddr(to);
    while (true) {
        const ssize_t sent = ::sendto(native(socket), data.data(), data.size(), kSendFlags,
                                      address.get(), address.length);
        if (sent >= 0) {
            return IoResult::done(static_cast<std::size_t>(sent));
        }
        if (would_block(errno)) {
            return IoResult::blocked();
        }
        if (errno != EINTR) {
            return os_error("sendto");
        }
    }
}

Result<IoResult> receive_from(SocketHandle socket, MutableBuffer buffer, Endpoint& from,
                              bool& truncated) {
    SockAddr address;
    iovec vector{};
    vector.iov_base = buffer.data();
    vector.iov_len = buffer.size();
    msghdr message{};
    message.msg_name = &address.storage;
    message.msg_namelen = sizeof(address.storage);
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    while (true) {
        const ssize_t received = ::recvmsg(native(socket), &message, 0);
        if (received >= 0) {
            truncated = (message.msg_flags & MSG_TRUNC) != 0;
            // socklen_t is a signed int on 32-bit Android; the kernel never returns a negative one.
            from = from_sockaddr(address.get(), static_cast<std::size_t>(message.msg_namelen))
                       .value_or(Endpoint{});
            return IoResult::done(static_cast<std::size_t>(received));
        }
        if (would_block(errno)) {
            return IoResult::blocked();
        }
        if (errno != EINTR) {
            return os_error("recvmsg");
        }
    }
}

Status shutdown_send(SocketHandle socket) {
    if (::shutdown(native(socket), SHUT_WR) != 0) {
        return os_error("shutdown");
    }
    return {};
}

Result<Endpoint> local_endpoint(SocketHandle socket) {
    SockAddr address;
    address.length = sizeof(address.storage);
    if (::getsockname(native(socket), address.get(), &address.length) != 0) {
        return os_error("getsockname");
    }
    if (const auto endpoint =
            from_sockaddr(address.get(), static_cast<std::size_t>(address.length))) {
        return *endpoint;
    }
    return Error(Errc::unsupported, "getsockname: not an IP socket");
}

Result<Endpoint> peer_endpoint(SocketHandle socket) {
    SockAddr address;
    address.length = sizeof(address.storage);
    if (::getpeername(native(socket), address.get(), &address.length) != 0) {
        return os_error("getpeername");
    }
    if (const auto endpoint =
            from_sockaddr(address.get(), static_cast<std::size_t>(address.length))) {
        return *endpoint;
    }
    return Error(Errc::unsupported, "getpeername: not an IP socket");
}

} // namespace degitx::net::detail
