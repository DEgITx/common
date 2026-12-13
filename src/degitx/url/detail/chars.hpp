#pragma once

// Character classes of RFC 3986 (appendix A) as one 256-entry table, shared by the parser and
// percent-encoding.

#include <degitx/core/ascii.hpp>

#include <array>
#include <cstdint>

namespace degitx::url::detail {

inline constexpr std::uint8_t kUnreserved = 1U << 0U; // ALPHA DIGIT - . _ ~
inline constexpr std::uint8_t kSubDelim = 1U << 1U;   // ! $ & ' ( ) * + , ; =
inline constexpr std::uint8_t kColon = 1U << 2U;      // :
inline constexpr std::uint8_t kAt = 1U << 3U;         // @
inline constexpr std::uint8_t kSlash = 1U << 4U;      // /
inline constexpr std::uint8_t kQuestion = 1U << 5U;   // ?
inline constexpr std::uint8_t kFormSafe = 1U << 6U;   // ALPHA DIGIT * - . _ (WHATWG urlencoded)

// Sets of the grammar's components (percent-encoded octets are allowed in all of them).
inline constexpr std::uint8_t kRegName = kUnreserved | kSubDelim;
inline constexpr std::uint8_t kUserinfo = kRegName | kColon;
inline constexpr std::uint8_t kPchar = kUserinfo | kAt;
inline constexpr std::uint8_t kPath = kPchar | kSlash;
inline constexpr std::uint8_t kQuery = kPath | kQuestion; // also the fragment

inline constexpr std::array<std::uint8_t, 256> kCharClass = [] {
    std::array<std::uint8_t, 256> table{};
    for (unsigned c = 0; c < 128; ++c) {
        const char ch = static_cast<char>(c);
        if (ascii_is_alnum(ch)) {
            table[c] = kUnreserved | kFormSafe;
        }
    }
    for (const char c : {'-', '.', '_'}) {
        table[static_cast<unsigned char>(c)] = kUnreserved | kFormSafe;
    }
    table['~'] = kUnreserved;
    for (const char c : {'!', '$', '&', '\'', '(', ')', '+', ',', ';', '='}) {
        table[static_cast<unsigned char>(c)] = kSubDelim;
    }
    table['*'] = kSubDelim | kFormSafe;
    table[':'] = kColon;
    table['@'] = kAt;
    table['/'] = kSlash;
    table['?'] = kQuestion;
    return table;
}();

[[nodiscard]] constexpr bool in_class(char c, std::uint8_t mask) noexcept {
    return (kCharClass[static_cast<unsigned char>(c)] & mask) != 0;
}

[[nodiscard]] constexpr unsigned hex_value(char c) noexcept {
    if (ascii_is_digit(c)) {
        return static_cast<unsigned>(c - '0');
    }
    return static_cast<unsigned>(ascii_to_lower(c) - 'a') + 10U;
}

inline constexpr std::array<char, 16> kUpperHex = {'0', '1', '2', '3', '4', '5', '6', '7',
                                                   '8', '9', 'A', 'B', 'C', 'D', 'E', 'F'};

} // namespace degitx::url::detail
