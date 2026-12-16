#pragma once

// Allocation-free text parsing shared by IpAddress and Endpoint.

#include <degitx/core/export.hpp>
#include <degitx/net/ip_address.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace degitx::net::detail {

// A dotted quad: exactly four decimal parts of one to three digits, no leading zeros.
[[nodiscard]] DEGITX_API std::optional<std::array<std::uint8_t, 4>>
parse_v4(std::string_view text) noexcept;

// IpAddress::parse without the Error.
[[nodiscard]] DEGITX_API std::optional<IpAddress> parse_ip(std::string_view text) noexcept;

// A decimal port: one to five digits, no sign, no leading zero, at most 65535.
[[nodiscard]] DEGITX_API std::optional<std::uint16_t> parse_port(std::string_view text) noexcept;

} // namespace degitx::net::detail
