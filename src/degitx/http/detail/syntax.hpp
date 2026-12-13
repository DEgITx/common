#pragma once

// Character classes of HTTP/1.1 (RFC 9110 §5.6, RFC 9112), one table lookup each.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace degitx::http::detail {

inline constexpr std::uint8_t kTchar = 1U;      // token characters
inline constexpr std::uint8_t kFieldChar = 2U;  // VCHAR, obs-text, SP, HTAB: field values, reasons
inline constexpr std::uint8_t kTargetChar = 4U; // request-target: RFC 3986 characters and '%'
inline constexpr std::uint8_t kQdtext = 8U;     // quoted-string text without '"' and '\'

inline constexpr std::array<std::uint8_t, 256> kCharClass = [] {
    std::array<std::uint8_t, 256> table{};
    for (std::size_t c = 0x21; c <= 0x7E; ++c) {
        table[c] |= kFieldChar | kQdtext;
    }
    for (std::size_t c = 0x80; c <= 0xFF; ++c) {
        table[c] |= kFieldChar | kQdtext; // obs-text
    }
    for (const char c : {' ', '\t'}) {
        table[static_cast<unsigned char>(c)] |= kFieldChar | kQdtext;
    }
    table['"'] &= static_cast<std::uint8_t>(~kQdtext);
    table['\\'] &= static_cast<std::uint8_t>(~kQdtext);

    const auto mark = [&](std::string_view chars, std::uint8_t cls) {
        for (const char c : chars) {
            table[static_cast<unsigned char>(c)] |= cls;
        }
    };
    constexpr std::string_view kAlnum =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    mark(kAlnum, kTchar | kTargetChar);
    mark("!#$%&'*+-.^_`|~", kTchar);
    // unreserved, sub-delims, ':' '@' '/' '?' (path and query), '[' ']' (IP literals in
    // absolute-form) and '%' (escapes, checked separately).
    mark("-._~!$&'()*+,;=:@/?[]%", kTargetChar);
    return table;
}();

[[nodiscard]] constexpr bool has_class(char c, std::uint8_t cls) noexcept {
    return (kCharClass[static_cast<unsigned char>(c)] & cls) != 0;
}

[[nodiscard]] constexpr bool is_tchar(char c) noexcept {
    return has_class(c, kTchar);
}

[[nodiscard]] constexpr bool is_ows(char c) noexcept {
    return c == ' ' || c == '\t';
}

// token = 1*tchar
[[nodiscard]] constexpr bool is_token(std::string_view text) noexcept {
    return !text.empty() && std::ranges::all_of(text, is_tchar);
}

// Only field-value characters (no CR, LF, NUL or other controls).
[[nodiscard]] constexpr bool is_field_text(std::string_view text) noexcept {
    return std::ranges::all_of(text, [](char c) { return has_class(c, kFieldChar); });
}

// field-value: field characters without whitespace at either end.
[[nodiscard]] constexpr bool is_field_value(std::string_view text) noexcept {
    return is_field_text(text) && (text.empty() || (!is_ows(text.front()) && !is_ows(text.back())));
}

[[nodiscard]] constexpr bool is_hex_digit(char c) noexcept {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Characters of a request-target, every '%' starting an escape of two hex digits.
[[nodiscard]] constexpr bool is_target_text(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (!has_class(text[i], kTargetChar)) {
            return false;
        }
        if (text[i] == '%') {
            if (text.size() - i < 3) {
                return false;
            }
            if (!is_hex_digit(text[i + 1]) || !is_hex_digit(text[i + 2])) {
                return false;
            }
            i += 2;
        }
    }
    return true;
}

[[nodiscard]] constexpr std::string_view trim_ows(std::string_view text) noexcept {
    while (!text.empty() && is_ows(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_ows(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace degitx::http::detail
