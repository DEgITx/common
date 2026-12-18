#pragma once

// IpAddress: a numeric IPv4 or IPv6 address, stored as bytes.
//
//   DEGITX_TRY_ASSIGN(net::IpAddress address, net::IpAddress::parse("2001:db8::1"));
//   address.is_v6();                                      // true
//   std::format("{}", net::IpAddress::v4(127, 0, 0, 1));  // "127.0.0.1"
//
// A small, trivially copyable value (24 bytes) that compares and hashes by its bytes. It never
// holds a host name: names are resolved by net::resolve(). A default IpAddress is 0.0.0.0.
//
// Text: parse() accepts the dotted quad (exactly four decimal parts, no leading zeros) and the
// IPv6 forms of RFC 4291 §2.2 (with "::" and a dotted-quad tail), plus a numeric zone index
// ("fe80::1%3"); it is strict and never consults the OS. to_string() follows RFC 5952: lowercase,
// the longest run of two or more zero groups shortened to "::", and IPv4-mapped addresses as
// "::ffff:1.2.3.4". parse(to_string(a)) == a for every address.
//
// IPv4-mapped IPv6 addresses (::ffff:a.b.c.d) are distinct from the IPv4 address they map:
// unmapped() converts one to the other (sockets of a dual-stack listener report mapped peers).
//
// Thread-safety: a value type.

#include <degitx/core/export.hpp>
#include <degitx/core/hash.hpp>
#include <degitx/core/result.hpp>

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace degitx::net {

enum class IpFamily : std::uint8_t {
    v4,
    v6,
};

class IpAddress {
public:
    // 0.0.0.0.
    constexpr IpAddress() noexcept = default;

    // a.b.c.d
    [[nodiscard]] static constexpr IpAddress v4(std::uint8_t a, std::uint8_t b, std::uint8_t c,
                                                std::uint8_t d) noexcept {
        IpAddress address;
        address.bytes_ = {a, b, c, d};
        return address;
    }
    // From the address as a number in host byte order (0x7f000001 is 127.0.0.1).
    [[nodiscard]] static constexpr IpAddress v4(std::uint32_t value) noexcept {
        return v4(static_cast<std::uint8_t>(value >> 24U), static_cast<std::uint8_t>(value >> 16U),
                  static_cast<std::uint8_t>(value >> 8U), static_cast<std::uint8_t>(value));
    }
    // From the 16 bytes in network order; `scope_id` is the zone (interface index) of a
    // link-local address, 0 for none.
    [[nodiscard]] static constexpr IpAddress v6(const std::array<std::uint8_t, 16>& bytes,
                                                std::uint32_t scope_id = 0) noexcept {
        IpAddress address;
        address.bytes_ = bytes;
        address.family_ = IpFamily::v6;
        address.scope_id_ = scope_id;
        return address;
    }

    // 0.0.0.0 or ::, the wildcard that binds every local interface.
    [[nodiscard]] static constexpr IpAddress any(IpFamily family) noexcept {
        return family == IpFamily::v4 ? IpAddress() : v6({});
    }
    // 127.0.0.1 or ::1.
    [[nodiscard]] static constexpr IpAddress loopback(IpFamily family) noexcept {
        return family == IpFamily::v4 ? v4(127, 0, 0, 1)
                                      : v6({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1});
    }

    // Exactly 4 (IPv4) or 16 (IPv6) bytes in network order, the compact wire form; any other
    // length is Errc::invalid_argument.
    [[nodiscard]] DEGITX_API static Result<IpAddress> from_bytes(std::span<const std::byte> bytes);

    // A numeric address (see the file comment); anything else is Errc::parse_error.
    [[nodiscard]] DEGITX_API static Result<IpAddress> parse(std::string_view text);

    [[nodiscard]] constexpr IpFamily family() const noexcept { return family_; }
    [[nodiscard]] constexpr bool is_v4() const noexcept { return family_ == IpFamily::v4; }
    [[nodiscard]] constexpr bool is_v6() const noexcept { return family_ == IpFamily::v6; }

    // The address bytes in network order: 4 or 16.
    [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
        return std::as_bytes(std::span(bytes_.data(), size()));
    }
    [[nodiscard]] constexpr std::size_t size() const noexcept { return is_v4() ? 4 : 16; }
    // An IPv4 address as a number in host byte order (0 for IPv6).
    [[nodiscard]] constexpr std::uint32_t v4_value() const noexcept {
        if (!is_v4()) {
            return 0;
        }
        return (std::uint32_t{bytes_[0]} << 24U) | (std::uint32_t{bytes_[1]} << 16U) |
               (std::uint32_t{bytes_[2]} << 8U) | std::uint32_t{bytes_[3]};
    }
    // The zone of an IPv6 address (0: none). Always 0 for IPv4.
    [[nodiscard]] constexpr std::uint32_t scope_id() const noexcept { return scope_id_; }

    // 0.0.0.0 or ::.
    [[nodiscard]] constexpr bool is_unspecified() const noexcept {
        for (std::size_t i = 0; i < size(); ++i) {
            if (bytes_[i] != 0) {
                return false;
            }
        }
        return true;
    }
    // 127.0.0.0/8 or ::1.
    [[nodiscard]] constexpr bool is_loopback() const noexcept {
        if (is_v4()) {
            return bytes_[0] == 127;
        }
        return *this == loopback(IpFamily::v6);
    }
    // 224.0.0.0/4 or ff00::/8.
    [[nodiscard]] constexpr bool is_multicast() const noexcept {
        return is_v4() ? (bytes_[0] & 0xF0U) == 0xE0U : bytes_[0] == 0xFF;
    }
    // 169.254.0.0/16 or fe80::/10.
    [[nodiscard]] constexpr bool is_link_local() const noexcept {
        return is_v4() ? bytes_[0] == 169 && bytes_[1] == 254
                       : bytes_[0] == 0xFE && (bytes_[1] & 0xC0U) == 0x80U;
    }
    // Private networks: 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16 (RFC 1918) or fc00::/7
    // (unique local, RFC 4193).
    [[nodiscard]] constexpr bool is_private() const noexcept {
        if (is_v6()) {
            return (bytes_[0] & 0xFEU) == 0xFCU;
        }
        return bytes_[0] == 10 || (bytes_[0] == 172 && (bytes_[1] & 0xF0U) == 16) ||
               (bytes_[0] == 192 && bytes_[1] == 168);
    }
    // An address another host on the Internet could have: not private, loopback, link-local or
    // multicast, nor of a block the IANA special-purpose registries set aside for other uses
    // (carrier-grade NAT, documentation, benchmarks, reserved). IPv6: within 2000::/3, the only
    // part handed out for global use. An IPv4-mapped address is judged by the one it maps.
    //
    // It says nothing about whether the host can be reached (a firewall, a NAT).
    [[nodiscard]] constexpr bool is_public() const noexcept {
        if (is_v4_mapped()) {
            return unmapped().is_public();
        }
        const std::uint8_t a = bytes_[0];
        const std::uint8_t b = bytes_[1];
        const std::uint8_t c = bytes_[2];
        const std::uint8_t d = bytes_[3];
        if (is_v6()) {
            const bool global = (a & 0xE0U) == 0x20U; // 2000::/3
            const bool documentation =
                (a == 0x20 && b == 0x01 && c == 0x0D && d == 0xB8) ||
                (a == 0x3F && b == 0xFF && c < 0x10); // 2001:db8::/32, 3fff::/20
            const bool benchmark = a == 0x20 && b == 0x01 && c == 0 && d == 2 && bytes_[4] == 0 &&
                                   bytes_[5] == 0; // 2001:2::/48
            return global && !documentation && !benchmark;
        }
        const bool reserved = a == 0 || a >= 240 ||                  // 0.0.0.0/8, 240.0.0.0/4
                              (a == 192 && b == 0 && c == 0);        // 192.0.0.0/24, IETF protocols
        const bool carrier_nat = a == 100 && (b & 0xC0U) == 64;      // 100.64.0.0/10, RFC 6598
        const bool benchmark = a == 198 && (b & 0xFEU) == 18;        // 198.18.0.0/15
        const bool documentation = (a == 192 && b == 0 && c == 2) || // 192.0.2.0/24
                                   (a == 198 && b == 51 && c == 100) || // 198.51.100.0/24
                                   (a == 203 && b == 0 && c == 113);    // 203.0.113.0/24
        return !reserved && !carrier_nat && !benchmark && !documentation && !is_private() &&
               !is_loopback() && !is_link_local() && !is_multicast();
    }
    // ::ffff:a.b.c.d
    [[nodiscard]] constexpr bool is_v4_mapped() const noexcept {
        if (!is_v6()) {
            return false;
        }
        for (std::size_t i = 0; i < 10; ++i) {
            if (bytes_[i] != 0) {
                return false;
            }
        }
        return bytes_[10] == 0xFF && bytes_[11] == 0xFF;
    }

    // The IPv4 address an IPv4-mapped address maps; any other address unchanged.
    [[nodiscard]] constexpr IpAddress unmapped() const noexcept {
        return is_v4_mapped() ? v4(bytes_[12], bytes_[13], bytes_[14], bytes_[15]) : *this;
    }
    // The IPv4-mapped form of an IPv4 address (for a dual-stack IPv6 socket); IPv6 unchanged.
    [[nodiscard]] constexpr IpAddress to_v6() const noexcept {
        if (is_v6()) {
            return *this;
        }
        return v6(
            {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, bytes_[0], bytes_[1], bytes_[2], bytes_[3]});
    }

    // The text form (see the file comment).
    [[nodiscard]] DEGITX_API std::string to_string() const;
    DEGITX_API void append_to(std::string& out) const;

    // IPv4 before IPv6, then by bytes, then by zone.
    friend constexpr bool operator==(const IpAddress&, const IpAddress&) noexcept = default;
    friend constexpr std::strong_ordering operator<=>(const IpAddress& a,
                                                      const IpAddress& b) noexcept {
        if (const auto order = a.family_ <=> b.family_; order != 0) {
            return order;
        }
        for (std::size_t i = 0; i < a.bytes_.size(); ++i) {
            if (const auto order = a.bytes_[i] <=> b.bytes_[i]; order != 0) {
                return order;
            }
        }
        return a.scope_id_ <=> b.scope_id_;
    }

private:
    // An IPv4 address uses the first 4 bytes; the rest stay zero, so == and hashing need no
    // masking.
    std::array<std::uint8_t, 16> bytes_{};
    std::uint32_t scope_id_ = 0;
    IpFamily family_ = IpFamily::v4;
};

} // namespace degitx::net

template <>
struct degitx::Hash<degitx::net::IpAddress> {
    [[nodiscard]] std::size_t operator()(const degitx::net::IpAddress& address) const noexcept {
        std::uint64_t hash = hash_bytes(address.bytes());
        hash = hash_combine(hash, static_cast<std::uint64_t>(address.scope_id()));
        return static_cast<std::size_t>(hash);
    }
};

template <>
struct std::hash<degitx::net::IpAddress> : degitx::Hash<degitx::net::IpAddress> {};

template <>
struct std::formatter<degitx::net::IpAddress> : std::formatter<std::string_view> {
    template <class FormatContext>
    auto format(const degitx::net::IpAddress& address, FormatContext& context) const {
        return std::formatter<std::string_view>::format(address.to_string(), context);
    }
};
