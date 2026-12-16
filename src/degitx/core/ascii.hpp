#pragma once

// ASCII character classes and case-insensitive comparison, independent of the C locale.
//
// Meant for protocol text: HTTP header names and tokens, MIME types, host names, enum-like
// configuration values. Only 'A'..'Z' and 'a'..'z' have a case; every other byte (including the
// bytes of UTF-8 sequences) is compared as is. Unicode case folding is out of scope.
//
//   ascii_is_digit / _alpha / _alnum / _upper / _lower / _hex_digit / _space   classes
//   ascii_to_lower / ascii_to_upper                                            one character
//   ascii_lower / ascii_upper          lowered copy of a string
//   ascii_lower_in_place / _upper_     in place
//   iequals / istarts_with / iends_with
//   AsciiCaseInsensitiveHash / AsciiCaseInsensitiveEqual
//       transparent hasher and equality for case-insensitive unordered containers:
//       std::unordered_map<std::string, V, AsciiCaseInsensitiveHash, AsciiCaseInsensitiveEqual>
//
// All functions are pure; thread-safe as long as the caller does not modify the text concurrently.

#include <degitx/core/hash.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace degitx {

[[nodiscard]] constexpr bool ascii_is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

[[nodiscard]] constexpr bool ascii_is_upper(char c) noexcept {
    return c >= 'A' && c <= 'Z';
}

[[nodiscard]] constexpr bool ascii_is_lower(char c) noexcept {
    return c >= 'a' && c <= 'z';
}

[[nodiscard]] constexpr bool ascii_is_alpha(char c) noexcept {
    return ascii_is_upper(c) || ascii_is_lower(c);
}

[[nodiscard]] constexpr bool ascii_is_alnum(char c) noexcept {
    return ascii_is_digit(c) || ascii_is_alpha(c);
}

[[nodiscard]] constexpr bool ascii_is_hex_digit(char c) noexcept {
    return ascii_is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Space, \t, \n, \v, \f, \r: the set of std::isspace in the "C" locale.
[[nodiscard]] constexpr bool ascii_is_space(char c) noexcept {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

[[nodiscard]] constexpr char ascii_to_lower(char c) noexcept {
    return ascii_is_upper(c) ? static_cast<char>(c + ('a' - 'A')) : c;
}

[[nodiscard]] constexpr char ascii_to_upper(char c) noexcept {
    return ascii_is_lower(c) ? static_cast<char>(c - ('a' - 'A')) : c;
}

constexpr void ascii_lower_in_place(std::span<char> text) noexcept {
    for (char& c : text) {
        c = ascii_to_lower(c);
    }
}

constexpr void ascii_upper_in_place(std::span<char> text) noexcept {
    for (char& c : text) {
        c = ascii_to_upper(c);
    }
}

[[nodiscard]] inline std::string ascii_lower(std::string_view text) {
    std::string result(text);
    ascii_lower_in_place(result);
    return result;
}

[[nodiscard]] inline std::string ascii_upper(std::string_view text) {
    std::string result(text);
    ascii_upper_in_place(result);
    return result;
}

[[nodiscard]] constexpr bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (ascii_to_lower(a[i]) != ascii_to_lower(b[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] constexpr bool istarts_with(std::string_view text, std::string_view prefix) noexcept {
    return text.size() >= prefix.size() && iequals(text.substr(0, prefix.size()), prefix);
}

[[nodiscard]] constexpr bool iends_with(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() &&
           iequals(text.substr(text.size() - suffix.size()), suffix);
}

// Hashes the ASCII-lowered text: keys that are iequals() hash equally. For text of at most 64
// bytes the value equals hash_bytes(ascii_lower(text)); longer text is hashed in 64-byte chunks,
// each seeded with the hash of the previous ones, so nothing is allocated.
struct AsciiCaseInsensitiveHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(std::string_view text) const noexcept {
        std::array<char, 64> chunk; // NOLINT(cppcoreguidelines-pro-type-member-init): written below
        std::uint64_t hash = 0;
        do {
            const std::size_t size = (std::min)(text.size(), chunk.size());
            for (std::size_t i = 0; i < size; ++i) {
                chunk[i] = ascii_to_lower(text[i]);
            }
            hash = hash_bytes(std::string_view(chunk.data(), size), hash);
            text.remove_prefix(size);
        } while (!text.empty());
        return static_cast<std::size_t>(hash);
    }
};

struct AsciiCaseInsensitiveEqual {
    using is_transparent = void;

    [[nodiscard]] constexpr bool operator()(std::string_view a, std::string_view b) const noexcept {
        return iequals(a, b);
    }
};

} // namespace degitx
