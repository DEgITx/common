#pragma once

// Hex and base64 (RFC 4648) encoding of byte sequences.
//
//   hex_encode(data, case)        "00ff..." (lower case by default)
//   hex_decode(text)              bytes; either letter case
//   hex_decode_to(text, out)      into a caller buffer of exactly text.size() / 2 bytes
//   base64_encode(data)           standard alphabet (+/), padded with '='
//   base64url_encode(data)        URL and file name safe alphabet (-_), no padding (JWT, RFC 7515)
//   base64_decode(text)           standard alphabet
//   base64url_decode(text)        URL alphabet
//
// Encoders accept bytes (std::span<const std::byte>) or text (std::string_view). Decoders are
// strict, for untrusted input: no whitespace or line breaks, no characters of the other
// alphabet. Padding is optional when decoding, but if present it must be complete (the text
// length is then a multiple of 4). Non-zero unused bits in the last character are rejected, so
// every byte sequence has exactly one accepted encoding per alphabet (RFC 4648 §3.5).
//
// Decoding errors are Errc::parse_error with the offending offset in the description;
// hex_decode_to with a wrongly sized buffer is Errc::invalid_argument.
//
// Pure functions; thread-safe as long as the caller does not modify the input concurrently.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace degitx {

enum class HexCase : std::uint8_t {
    lower,
    upper
};

[[nodiscard]] DEGITX_API std::string hex_encode(std::span<const std::byte> data,
                                                HexCase letter_case = HexCase::lower);

[[nodiscard]] inline std::string hex_encode(std::string_view data,
                                            HexCase letter_case = HexCase::lower) {
    return hex_encode(std::as_bytes(std::span(data.data(), data.size())), letter_case);
}

[[nodiscard]] DEGITX_API Result<std::vector<std::byte>> hex_decode(std::string_view text);

// Decodes into `out`, whose size must be exactly text.size() / 2 (a digest or a key of known
// length). On error the contents of `out` are unspecified.
[[nodiscard]] DEGITX_API Status hex_decode_to(std::string_view text, std::span<std::byte> out);

[[nodiscard]] DEGITX_API std::string base64_encode(std::span<const std::byte> data);

[[nodiscard]] inline std::string base64_encode(std::string_view data) {
    return base64_encode(std::as_bytes(std::span(data.data(), data.size())));
}

[[nodiscard]] DEGITX_API std::string base64url_encode(std::span<const std::byte> data);

[[nodiscard]] inline std::string base64url_encode(std::string_view data) {
    return base64url_encode(std::as_bytes(std::span(data.data(), data.size())));
}

[[nodiscard]] DEGITX_API Result<std::vector<std::byte>> base64_decode(std::string_view text);
[[nodiscard]] DEGITX_API Result<std::vector<std::byte>> base64url_decode(std::string_view text);

} // namespace degitx
