#pragma once

// OS socket headers and the conversions between Endpoint and sockaddr (private).

#include <degitx/core/error.hpp>
#include <degitx/net/endpoint.hpp>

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
#include <netinet/in.h>
#include <sys/socket.h>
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

[[nodiscard]] inline SockAddr to_sockaddr(const Endpoint& endpoint) noexcept {
    SockAddr address;
    const auto bytes = endpoint.address.bytes();
    if (endpoint.address.is_v4()) {
        sockaddr_in in{};
        in.sin_family = AF_INET;
        in.sin_port = htons(endpoint.port);
        std::memcpy(&in.sin_addr, bytes.data(), 4);
        std::memcpy(&address.storage, &in, sizeof(in));
        address.length = static_cast<SockLen>(sizeof(in));
    } else {
        sockaddr_in6 in6{};
        in6.sin6_family = AF_INET6;
        in6.sin6_port = htons(endpoint.port);
        std::memcpy(&in6.sin6_addr, bytes.data(), 16);
        in6.sin6_scope_id = endpoint.address.scope_id();
        std::memcpy(&address.storage, &in6, sizeof(in6));
        address.length = static_cast<SockLen>(sizeof(in6));
    }
    return address;
}

// AF_INET or AF_INET6; nullopt for other families.
[[nodiscard]] inline std::optional<Endpoint> from_sockaddr(const sockaddr* address,
                                                           std::size_t length) noexcept {
    if (address == nullptr || length < sizeof(address->sa_family)) {
        return std::nullopt;
    }
    if (address->sa_family == AF_INET && length >= sizeof(sockaddr_in)) {
        sockaddr_in in{};
        std::memcpy(&in, address, sizeof(in));
        std::array<std::uint8_t, 4> bytes{};
        std::memcpy(bytes.data(), &in.sin_addr, 4);
        return Endpoint{.address = IpAddress::v4(bytes[0], bytes[1], bytes[2], bytes[3]),
                        .port = ntohs(in.sin_port)};
    }
    if (address->sa_family == AF_INET6 && length >= sizeof(sockaddr_in6)) {
        sockaddr_in6 in6{};
        std::memcpy(&in6, address, sizeof(in6));
        std::array<std::uint8_t, 16> bytes{};
        std::memcpy(bytes.data(), &in6.sin6_addr, 16);
        return Endpoint{.address = IpAddress::v6(bytes, in6.sin6_scope_id),
                        .port = ntohs(in6.sin6_port)};
    }
    return std::nullopt;
}

[[nodiscard]] inline int native_family(IpFamily family) noexcept {
    return family == IpFamily::v4 ? AF_INET : AF_INET6;
}

} // namespace degitx::net::detail
