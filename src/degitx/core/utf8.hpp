#pragma once

// UTF-8 validation, decoding and encoding (Unicode 15, RFC 3629).
//
// Valid UTF-8 is the shortest encoding of a Unicode scalar value (U+0000..U+10FFFF except the
// surrogates U+D800..U+DFFF). Overlong forms, surrogates, values above U+10FFFF, stray
// continuation bytes and truncated sequences are invalid.
//
// Invalid input is replaced per "maximal subpart" (Unicode §3.9, U+FFFD substitution, the
// practice of the WHATWG Encoding Standard): each maximal prefix of a would-be sequence counts
// as one error. "\xF1\x80\x80\xE1\x80\xC2" therefore decodes as three U+FFFD, not one or six.
//
//   utf8_is_valid(text)          whole text valid
//   utf8_valid_prefix(text)      byte length of the longest valid prefix
//   utf8_decode(text)            the first code point (or error) and its byte length
//   utf8_encode(cp, out)         1..4 bytes into a buffer; 0 for non-scalar values
//   utf8_append(out, cp)         append to a std::string
//   utf8_sanitize(text)          copy with invalid parts replaced by U+FFFD
//   utf8_append_sanitized(out, text)
//   utf8_truncate(text, n)       prefix of at most n bytes that does not split a code point
//
// Pure functions; thread-safe as long as the caller does not modify the text concurrently.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace degitx {

// Spelled as an escape: a consumer's compiler may read headers in a non-UTF-8 code page (MSVC
// without /utf-8), and the character itself would then be several characters.
inline constexpr char32_t kReplacementCharacter = U'\uFFFD';
inline constexpr std::size_t kUtf8MaxSequenceSize = 4;

// True for Unicode scalar values: the code points that UTF-8 may encode.
[[nodiscard]] constexpr bool is_unicode_scalar(char32_t code_point) noexcept {
    return code_point < 0xD800 || (code_point > 0xDFFF && code_point <= 0x10FFFF);
}

struct Utf8Decoded {
    char32_t code_point = kReplacementCharacter; // kReplacementCharacter when !valid
    std::uint8_t size = 0;                       // bytes consumed: 1..4; 0 only for empty input
    bool valid = false;
};

// Decodes the code point at the start of `text`. On invalid input returns
// {kReplacementCharacter, n, false}, where n >= 1 is the length of the maximal subpart, so a
// decoding loop always makes progress and substitutes errors the standard way. Empty input
// gives {kReplacementCharacter, 0, false}.
[[nodiscard]] constexpr Utf8Decoded utf8_decode(std::string_view text) noexcept {
    if (text.empty()) {
        return {};
    }
    const auto lead = static_cast<unsigned char>(text[0]);
    if (lead < 0x80) {
        return {.code_point = lead, .size = 1, .valid = true};
    }
    // Unicode Table 3-7: the lead byte fixes the length and the range of the second byte
    // (narrowed for E0 / ED / F0 / F4 to exclude overlong forms, surrogates and > U+10FFFF).
    std::size_t continuation = 0;
    unsigned char low = 0x80;
    unsigned char high = 0xBF;
    char32_t code_point = 0;
    if (lead < 0xC2) {
        return {.code_point = kReplacementCharacter,
                .size = 1,
                .valid = false}; // continuation byte or overlong C0 / C1
    }
    if (lead < 0xE0) {
        continuation = 1;
        code_point = lead & 0x1FU;
    } else if (lead < 0xF0) {
        continuation = 2;
        code_point = lead & 0x0FU;
        low = lead == 0xE0 ? 0xA0 : 0x80;
        high = lead == 0xED ? 0x9F : 0xBF;
    } else if (lead < 0xF5) {
        continuation = 3;
        code_point = lead & 0x07U;
        low = lead == 0xF0 ? 0x90 : 0x80;
        high = lead == 0xF4 ? 0x8F : 0xBF;
    } else {
        return {.code_point = kReplacementCharacter, .size = 1, .valid = false};
    }
    for (std::size_t i = 1; i <= continuation; ++i) {
        if (i >= text.size()) {
            return {.code_point = kReplacementCharacter,
                    .size = static_cast<std::uint8_t>(i),
                    .valid = false};
        }
        const auto byte = static_cast<unsigned char>(text[i]);
        if (byte < low || byte > high) {
            return {.code_point = kReplacementCharacter,
                    .size = static_cast<std::uint8_t>(i),
                    .valid = false};
        }
        low = 0x80;
        high = 0xBF;
        code_point = (code_point << 6U) | (byte & 0x3FU);
    }
    return {.code_point = code_point,
            .size = static_cast<std::uint8_t>(continuation + 1),
            .valid = true};
}

// Writes the UTF-8 encoding of `code_point` to `out` and returns its length (1..4), or returns
// 0 and writes nothing if `code_point` is not a Unicode scalar value.
[[nodiscard]] constexpr std::size_t
utf8_encode(char32_t code_point, std::span<char, kUtf8MaxSequenceSize> out) noexcept {
    const auto byte = [](char32_t value) {
        return static_cast<char>(static_cast<unsigned char>(value));
    };
    if (code_point < 0x80) {
        out[0] = byte(code_point);
        return 1;
    }
    if (code_point < 0x800) {
        out[0] = byte(0xC0U | (code_point >> 6U));
        out[1] = byte(0x80U | (code_point & 0x3FU));
        return 2;
    }
    if (!is_unicode_scalar(code_point)) {
        return 0;
    }
    if (code_point < 0x10000) {
        out[0] = byte(0xE0U | (code_point >> 12U));
        out[1] = byte(0x80U | ((code_point >> 6U) & 0x3FU));
        out[2] = byte(0x80U | (code_point & 0x3FU));
        return 3;
    }
    out[0] = byte(0xF0U | (code_point >> 18U));
    out[1] = byte(0x80U | ((code_point >> 12U) & 0x3FU));
    out[2] = byte(0x80U | ((code_point >> 6U) & 0x3FU));
    out[3] = byte(0x80U | (code_point & 0x3FU));
    return 4;
}

// Appends the encoding of `code_point`. Returns false and appends nothing if it is not a
// Unicode scalar value (the caller decides between an error and kReplacementCharacter).
inline bool utf8_append(std::string& out, char32_t code_point) {
    std::array<char, kUtf8MaxSequenceSize> buffer{};
    const std::size_t size = utf8_encode(code_point, buffer);
    out.append(buffer.data(), size);
    return size != 0;
}

[[nodiscard]] DEGITX_API std::size_t utf8_valid_prefix(std::string_view text) noexcept;

[[nodiscard]] inline bool utf8_is_valid(std::string_view text) noexcept {
    return utf8_valid_prefix(text) == text.size();
}

// Validates text that arrives in pieces split anywhere, even inside a code point (WebSocket
// text messages, streamed bodies), and fails as soon as a piece makes it invalid, without
// buffering more than the 1..3 bytes of a code point cut by the split.
//
//   Utf8Validator check;
//   for each piece:  if (!check.feed(piece)) -> invalid
//   at the end:      if (!check.complete()) -> ends inside a code point
class Utf8Validator {
public:
    // false once the text fed so far cannot begin valid UTF-8; then false until reset().
    [[nodiscard]] DEGITX_API bool feed(std::string_view piece) noexcept;
    // The text fed so far is valid and ends at a code point boundary.
    [[nodiscard]] bool complete() const noexcept { return valid_ && pending_size_ == 0; }
    // No invalid byte so far (the end may still be inside a code point).
    [[nodiscard]] bool valid() const noexcept { return valid_; }
    void reset() noexcept {
        pending_size_ = 0;
        valid_ = true;
    }

private:
    // Keeps `rest` (what follows the valid prefix of a piece) if it is the start of a code point
    // that the next piece may complete; false if it is invalid already.
    [[nodiscard]] DEGITX_API bool keep_incomplete(std::string_view rest) noexcept;

    std::array<char, kUtf8MaxSequenceSize> pending_{};
    std::uint8_t pending_size_ = 0;
    bool valid_ = true;
};

// Appends `text` with every maximal invalid subpart replaced by U+FFFD (EF BF BD). Valid text
// is appended unchanged.
DEGITX_API void utf8_append_sanitized(std::string& out, std::string_view text);

[[nodiscard]] inline std::string utf8_sanitize(std::string_view text) {
    std::string result;
    utf8_append_sanitized(result, text);
    return result;
}

// The longest prefix of `text` with at most `max_size` bytes that does not end inside a UTF-8
// sequence: for valid text the result is valid. The cut moves back over at most three
// continuation bytes, so for invalid text it is bounded and never fails.
[[nodiscard]] constexpr std::string_view utf8_truncate(std::string_view text,
                                                       std::size_t max_size) noexcept {
    if (text.size() <= max_size) {
        return text;
    }
    std::size_t cut = max_size;
    for (std::size_t step = 0; step < kUtf8MaxSequenceSize - 1 && cut > 0 &&
                               (static_cast<unsigned char>(text[cut]) & 0xC0U) == 0x80U;
         ++step) {
        --cut;
    }
    return text.substr(0, cut);
}

} // namespace degitx
