#pragma once

// Address: an IP and a port. HostPort: a host name or address and a port, as text.
//
//   DEGITX_TRY_ASSIGN(net::Address address, net::Address::parse("[::1]:8080"));
//   std::format("{}", net::Address{net::IpAddress::v4(10, 0, 0, 1), 80});   // "10.0.0.1:80"
//
//   DEGITX_TRY_ASSIGN(net::HostPort target, net::split_host_port("example.com:443"));
//   // target.host == "example.com", target.port == 443: resolve or connect by name
//
// Text: IPv4 addresses are "a.b.c.d:port"; IPv6 addresses are bracketed, "[ip]:port" or
// "[ip%zone]:port", so the IP's colons never mix with the port's. Ports are decimal,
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

struct Address {
    IpAddress ip;
    std::uint16_t port = 0;

    // "a.b.c.d:port" or "[v6]:port"; anything else is Errc::parse_error.
    [[nodiscard]] DEGITX_API static Result<Address> parse(std::string_view text);

    [[nodiscard]] DEGITX_API std::string to_string() const;
    DEGITX_API void append_to(std::string& out) const;

    // By IP, then by port.
    friend constexpr bool operator==(const Address&, const Address&) noexcept = default;
    friend constexpr std::strong_ordering operator<=>(const Address&,
                                                      const Address&) noexcept = default;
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
struct degitx::Hash<degitx::net::Address> {
    [[nodiscard]] std::size_t operator()(const degitx::net::Address& address) const noexcept {
        const std::uint64_t hash = Hash<degitx::net::IpAddress>{}(address.ip);
        return static_cast<std::size_t>(hash_combine(hash, address.port));
    }
};

template <>
struct std::hash<degitx::net::Address> : degitx::Hash<degitx::net::Address> {};

template <>
struct std::formatter<degitx::net::Address> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(const degitx::net::Address& address, FormatContext& context) const {
        return std::formatter<std::string_view>::format(address.to_string(), context);
    }
};
