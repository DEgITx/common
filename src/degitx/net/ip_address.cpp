#include <degitx/core/ascii.hpp>
#include <degitx/net/detail/parse.hpp>
#include <degitx/net/ip_address.hpp>

#include <array>
#include <charconv>
#include <cstring>
#include <optional>

namespace degitx::net {
namespace detail {

std::optional<std::array<std::uint8_t, 4>> parse_v4(std::string_view text) noexcept {
    std::array<std::uint8_t, 4> bytes{};
    std::size_t part = 0;
    std::size_t i = 0;
    while (true) {
        // One to three digits, no leading zero, at most 255.
        const std::size_t start = i;
        unsigned value = 0;
        while (i < text.size() && i - start < 3 && ascii_is_digit(text[i])) {
            value = value * 10 + static_cast<unsigned>(text[i] - '0');
            ++i;
        }
        const std::size_t digits = i - start;
        if (digits == 0 || value > 255 || (digits > 1 && text[start] == '0')) {
            return std::nullopt;
        }
        bytes[part++] = static_cast<std::uint8_t>(value);
        if (part == 4) {
            break;
        }
        if (i >= text.size() || text[i] != '.') {
            return std::nullopt;
        }
        ++i;
    }
    if (i != text.size()) {
        return std::nullopt;
    }
    return bytes;
}

namespace {

[[nodiscard]] int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// RFC 4291 §2.2: groups of one to four hex digits, at most one "::" standing for one or more
// zero groups, and optionally a dotted quad as the last 32 bits.
[[nodiscard]] std::optional<std::array<std::uint8_t, 16>> parse_v6(std::string_view text) noexcept {
    std::array<std::uint8_t, 16> bytes{};
    std::size_t filled = 0;         // bytes written
    std::optional<std::size_t> gap; // where "::" stands, in bytes
    std::size_t i = 0;
    if (text.starts_with("::")) {
        gap = 0;
        i = 2;
        if (i == text.size()) {
            return bytes;
        }
    } else if (text.starts_with(':')) {
        return std::nullopt;
    }
    while (true) {
        // One group (or the dotted-quad tail).
        const std::size_t start = i;
        unsigned value = 0;
        while (i < text.size() && i - start < 4) {
            const int digit = hex_value(text[i]);
            if (digit < 0) {
                break;
            }
            value = value * 16 + static_cast<unsigned>(digit);
            ++i;
        }
        if (i < text.size() && text[i] == '.') {
            if (filled + 4 > bytes.size()) {
                return std::nullopt;
            }
            const auto v4 = parse_v4(text.substr(start));
            if (!v4) {
                return std::nullopt;
            }
            std::memcpy(bytes.data() + filled, v4->data(), 4);
            filled += 4;
            break;
        }
        if (i == start || filled + 2 > bytes.size()) {
            return std::nullopt; // empty group (":1:", "1:::"), or a ninth group
        }
        bytes[filled++] = static_cast<std::uint8_t>(value >> 8U);
        bytes[filled++] = static_cast<std::uint8_t>(value);
        if (i == text.size()) {
            break;
        }
        if (text[i] != ':') {
            return std::nullopt; // a fifth hex digit or a stray character
        }
        ++i;
        if (i < text.size() && text[i] == ':') {
            if (gap) {
                return std::nullopt; // a second "::"
            }
            gap = filled;
            ++i;
            if (i == text.size()) {
                break;
            }
        } else if (i == text.size()) {
            return std::nullopt; // trailing single ':'
        }
    }
    if (gap) {
        // "::" stands for at least one group: 8 explicit groups leave it nothing.
        if (filled == bytes.size()) {
            return std::nullopt;
        }
        const std::size_t tail = filled - *gap;
        const std::size_t to = bytes.size() - tail;
        std::memmove(bytes.data() + to, bytes.data() + *gap, tail);
        std::memset(bytes.data() + *gap, 0, to - *gap);
    } else if (filled != bytes.size()) {
        return std::nullopt;
    }
    return bytes;
}

} // namespace

std::optional<IpAddress> parse_ip(std::string_view text) noexcept {
    if (text.find(':') == std::string_view::npos) {
        const auto v4 = parse_v4(text);
        if (!v4) {
            return std::nullopt;
        }
        return IpAddress::v4((*v4)[0], (*v4)[1], (*v4)[2], (*v4)[3]);
    }
    std::uint32_t scope_id = 0;
    if (const std::size_t percent = text.find('%'); percent != std::string_view::npos) {
        // A numeric zone: decimal digits, no sign, no leading zero, fits 32 bits.
        const std::string_view zone = text.substr(percent + 1);
        if (zone.empty() || (zone.size() > 1 && zone[0] == '0') || !ascii_is_digit(zone[0])) {
            return std::nullopt;
        }
        const auto [end, error] =
            std::from_chars(zone.data(), zone.data() + zone.size(), scope_id, 10);
        if (error != std::errc() || end != zone.data() + zone.size()) {
            return std::nullopt;
        }
        text = text.substr(0, percent);
    }
    const auto v6 = parse_v6(text);
    if (!v6) {
        return std::nullopt;
    }
    return IpAddress::v6(*v6, scope_id);
}

} // namespace detail

Result<IpAddress> IpAddress::from_bytes(std::span<const std::byte> bytes) {
    if (bytes.size() == 4) {
        return v4(std::to_integer<std::uint8_t>(bytes[0]), std::to_integer<std::uint8_t>(bytes[1]),
                  std::to_integer<std::uint8_t>(bytes[2]), std::to_integer<std::uint8_t>(bytes[3]));
    }
    if (bytes.size() == 16) {
        std::array<std::uint8_t, 16> octets{};
        std::memcpy(octets.data(), bytes.data(), octets.size());
        return v6(octets);
    }
    return Error(Errc::invalid_argument, "an IP address has 4 or 16 bytes");
}

Result<IpAddress> IpAddress::parse(std::string_view text) {
    if (const auto address = detail::parse_ip(text)) {
        return *address;
    }
    return Error(Errc::parse_error, "not a numeric IP address");
}

void IpAddress::append_to(std::string& out) const {
    // The text is at most 50 characters (eight full groups and a 10-digit scope id), so the
    // bounds check in put() never fails; without it GCC -O3 reports a false
    // -Wstringop-overflow, as to_chars may return the end as far as GCC knows.
    std::array<char, 64> buffer{};
    char* p = buffer.data();
    char* const limit = buffer.data() + buffer.size();
    const auto put = [&](char c) {
        if (p != limit) {
            *p++ = c;
        }
    };
    const auto put_decimal = [&](unsigned value) {
        p = std::to_chars(p, limit, value).ptr;
    };
    if (is_v4()) {
        for (std::size_t i = 0; i < 4; ++i) {
            if (i != 0) {
                put('.');
            }
            put_decimal(bytes_[i]);
        }
        out.append(buffer.data(), p);
        return;
    }

    std::array<unsigned, 8> groups{};
    for (std::size_t i = 0; i < groups.size(); ++i) {
        groups[i] = (unsigned{bytes_[2 * i]} << 8U) | unsigned{bytes_[(2 * i) + 1]};
    }
    // RFC 5952 §4.2: the longest run of two or more zero groups (the first of equal ones).
    std::size_t best_start = groups.size();
    std::size_t best_length = 1;
    for (std::size_t i = 0; i < groups.size();) {
        if (groups[i] != 0) {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < groups.size() && groups[end] == 0) {
            ++end;
        }
        if (end - i > best_length) {
            best_start = i;
            best_length = end - i;
        }
        i = end;
    }
    // RFC 5952 §5: IPv4-mapped addresses end in a dotted quad.
    const bool mapped = is_v4_mapped();
    const std::size_t hex_groups = mapped ? 6 : 8;
    for (std::size_t i = 0; i < hex_groups;) {
        if (i == best_start) {
            put(':');
            put(':');
            i += best_length;
            continue;
        }
        if (i != 0 && i != best_start + best_length) {
            put(':');
        }
        p = std::to_chars(p, limit, groups[i], 16).ptr;
        ++i;
    }
    if (mapped) {
        put(':');
        for (std::size_t i = 12; i < 16; ++i) {
            if (i != 12) {
                put('.');
            }
            put_decimal(bytes_[i]);
        }
    }
    if (scope_id_ != 0) {
        put('%');
        put_decimal(scope_id_);
    }
    out.append(buffer.data(), p);
}

std::string IpAddress::to_string() const {
    std::string text;
    append_to(text);
    return text;
}

} // namespace degitx::net
