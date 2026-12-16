#pragma once

// Endpoint: an IP address and a port. HostPort: a host name or address and a port, as text.
//
//   DEGITX_TRY_ASSIGN(net::Endpoint endpoint, net::Endpoint::parse("[::1]:8080"));
//   std::format("{}", net::Endpoint{net::IpAddress::v4(10, 0, 0, 1), 80});   // "10.0.0.1:80"
//
//   DEGITX_TRY_ASSIGN(net::HostPort target, net::split_host_port("example.com:443"));
//   // target.host == "example.com", target.port == 443: resolve or connect by name
//
// Text: IPv4 endpoints are "a.b.c.d:port"; IPv6 endpoints are bracketed, "[addr]:port" or
// "[addr%zone]:port", so the address's colons never mix with the port's. Ports are decimal,
// 0 to 65535, without sign or leading zeros. parse() is the exact inverse of to_string().
//
// Thread-safety: value types.

#include <degitx/core/export.hpp>
#include <degitx/core/hash.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/ip_address.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>

namespace degitx::net {

struct Endpoint {
    IpAddress address;
    std::uint16_t port = 0;

    // "a.b.c.d:port" or "[v6]:port"; anything else is Errc::parse_error.
    [[nodiscard]] DEGITX_API static Result<Endpoint> parse(std::string_view text);

    [[nodiscard]] DEGITX_API std::string to_string() const;
    DEGITX_API void append_to(std::string& out) const;

    // By address, then by port.
    friend constexpr bool operator==(const Endpoint&, const Endpoint&) noexcept = default;
    friend constexpr std::strong_ordering operator<=>(const Endpoint&,
                                                      const Endpoint&) noexcept = default;
};

// A host and a port, as given by a user or a configuration file. `host` is a view into the text
// that was split.
struct HostPort {
    std::string_view host; // a name or a numeric address (without brackets)
    std::uint16_t port = 0;
};

// Splits "host:port", "a.b.c.d:port" or "[v6]:port". The host is not validated beyond that: it
// is non-empty, and an unbracketed host contains no ':' (which would make the port ambiguous).
// Errc::parse_error otherwise.
[[nodiscard]] DEGITX_API Result<HostPort> split_host_port(std::string_view text);

} // namespace degitx::net

template <>
struct degitx::Hash<degitx::net::Endpoint> {
    [[nodiscard]] std::size_t operator()(const degitx::net::Endpoint& endpoint) const noexcept {
        const std::uint64_t hash = Hash<degitx::net::IpAddress>{}(endpoint.address);
        return static_cast<std::size_t>(hash_combine(hash, endpoint.port));
    }
};

template <>
struct std::hash<degitx::net::Endpoint> : degitx::Hash<degitx::net::Endpoint> {};

template <>
struct std::formatter<degitx::net::Endpoint> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(const degitx::net::Endpoint& endpoint, FormatContext& context) const {
        return std::formatter<std::string_view>::format(endpoint.to_string(), context);
    }
};
