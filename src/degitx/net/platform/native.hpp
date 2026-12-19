#pragma once

// OS socket headers, the OS errors of socket calls, and the conversions between Address and
// sockaddr (private).

#include <degitx/async/socket_handle.hpp>
#include <degitx/core/error.hpp>
#include <degitx/net/address.hpp>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#if defined(__APPLE__) && !defined(__APPLE_USE_RFC_3542)
#define __APPLE_USE_RFC_3542 // IPV6_RECVPKTINFO // NOLINT(bugprone-reserved-identifier)
#endif
#include <netinet/in.h>
#include <sys/socket.h>

#include <cerrno>
#endif

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>

namespace degitx::net::detail {

#if defined(_WIN32)
using NativeSocket = SOCKET;
using SockLen = int;
#else
using NativeSocket = int;
using SockLen = socklen_t;
#endif

[[nodiscard]] inline NativeSocket native(async::SocketHandle socket) noexcept {
    return static_cast<NativeSocket>(socket);
}

// The error of the socket call that just failed.
[[nodiscard]] inline int last_error() noexcept {
#if defined(_WIN32)
    return ::WSAGetLastError();
#else
    return errno;
#endif
}

[[nodiscard]] inline bool would_block(int error) noexcept {
#if defined(_WIN32)
    return error == WSAEWOULDBLOCK;
#elif EAGAIN == EWOULDBLOCK
    return error == EAGAIN; // GCC -Wlogical-op rejects comparing with the same value twice
#else
    return error == EAGAIN || error == EWOULDBLOCK;
#endif
}

[[nodiscard]] inline Error socket_error(int error, const char* what) {
#if defined(_WIN32)
    return Error::from_win32(static_cast<std::uint32_t>(error)).with_context(what);
#else
    return Error::from_errno(error).with_context(what);
#endif
}

// sockaddr_storage with the length that is in use.
struct SockAddr {
    sockaddr_storage storage{};
    SockLen length = 0;

    [[nodiscard]] sockaddr* get() noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        return reinterpret_cast<sockaddr*>(&storage);
    }
    [[nodiscard]] const sockaddr* get() const noexcept {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        return reinterpret_cast<const sockaddr*>(&storage);
    }
};

[[nodiscard]] inline SockAddr to_sockaddr(const Address& address) noexcept {
    SockAddr raw;
    const auto bytes = address.ip.bytes();
    if (address.ip.is_v4()) {
        sockaddr_in in{};
#if defined(__APPLE__)
        in.sin_len = sizeof(in); // which the multicast options insist on
#endif
        in.sin_family = AF_INET;
        in.sin_port = htons(address.port);
        std::memcpy(&in.sin_addr, bytes.data(), 4);
        std::memcpy(&raw.storage, &in, sizeof(in));
        raw.length = static_cast<SockLen>(sizeof(in));
    } else {
        sockaddr_in6 in6{};
#if defined(__APPLE__)
        in6.sin6_len = sizeof(in6);
#endif
        in6.sin6_family = AF_INET6;
        in6.sin6_port = htons(address.port);
        std::memcpy(&in6.sin6_addr, bytes.data(), 16);
        in6.sin6_scope_id = address.ip.scope_id();
        std::memcpy(&raw.storage, &in6, sizeof(in6));
        raw.length = static_cast<SockLen>(sizeof(in6));
    }
    return raw;
}

// For a socket of `family`: an IPv6 socket takes an IPv4 address only as ::ffff:a.b.c.d.
[[nodiscard]] inline SockAddr to_sockaddr(const Address& address, IpFamily family) noexcept {
    if (family == IpFamily::v6 && address.ip.is_v4()) {
        return to_sockaddr(Address{.ip = address.ip.to_v6(), .port = address.port});
    }
    return to_sockaddr(address);
}

[[nodiscard]] inline IpAddress from_native_v6(const std::array<std::uint8_t, 16>& bytes,
                                              std::uint32_t scope_id) noexcept {
    const IpAddress ip = IpAddress::v6(bytes);
    if (ip.is_link_local() || ip.is_multicast()) {
        return IpAddress::v6(bytes, scope_id);
    }
    return ip.unmapped();
}

// AF_INET or AF_INET6; nullopt for other families. One address has one value, whatever socket
// reports it: an IPv4 peer of a dual-stack socket (::ffff:a.b.c.d) is an IPv4 address, and only
// an address that means nothing without its zone carries one.
[[nodiscard]] inline std::optional<Address> from_sockaddr(const sockaddr* raw,
                                                          std::size_t length) noexcept {
    if (raw == nullptr || length < sizeof(raw->sa_family)) {
        return std::nullopt;
    }
    if (raw->sa_family == AF_INET && length >= sizeof(sockaddr_in)) {
        sockaddr_in in{};
        std::memcpy(&in, raw, sizeof(in));
        std::array<std::uint8_t, 4> bytes{};
        std::memcpy(bytes.data(), &in.sin_addr, 4);
        return Address{.ip = IpAddress::v4(bytes[0], bytes[1], bytes[2], bytes[3]),
                       .port = ntohs(in.sin_port)};
    }
    if (raw->sa_family == AF_INET6 && length >= sizeof(sockaddr_in6)) {
        sockaddr_in6 in6{};
        std::memcpy(&in6, raw, sizeof(in6));
        std::array<std::uint8_t, 16> bytes{};
        std::memcpy(bytes.data(), &in6.sin6_addr, 16);
        return Address{.ip = from_native_v6(bytes, in6.sin6_scope_id),
                       .port = ntohs(in6.sin6_port)};
    }
    return std::nullopt;
}

[[nodiscard]] inline int native_family(IpFamily family) noexcept {
    return family == IpFamily::v4 ? AF_INET : AF_INET6;
}

} // namespace degitx::net::detail
