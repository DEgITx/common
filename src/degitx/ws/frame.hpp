#pragma once

// WebSocket frames (RFC 6455 §5): opcodes, close codes, writing frames and masking.
//
//   std::string out;
//   ws::append_frame(out, ws::Opcode::text, "hello");                  // a server's frame
//   ws::append_frame(out, ws::Opcode::text, "hello", {.mask = key});   // a client's: masked
//   DEGITX_TRY(ws::append_close(out, ws::kCloseNormal, "bye"));
//
// A frame is a header of 2 to 14 bytes (FIN, RSV1-3, opcode, MASK, a 7-, 16- or 64-bit payload
// length in the shortest form, the masking key) and the payload. Frames from a client are
// masked with a key that must be unpredictable (a fresh key per frame from a strong random
// source); frames from a server are not. A server can therefore encode a message once and
// send the same bytes to many clients.
//
// Control frames (close, ping, pong) carry at most 125 bytes and are never fragmented; a data
// message (text or binary) may be split into a first frame and continuation frames, the last
// one with FIN set.
//
// Thread-safety: pure functions.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace degitx::ws {

enum class Opcode : std::uint8_t {
    continuation = 0x0,
    text = 0x1,
    binary = 0x2,
    close = 0x8,
    ping = 0x9,
    pong = 0xA,
};

[[nodiscard]] constexpr bool is_control(Opcode opcode) noexcept {
    return (static_cast<std::uint8_t>(opcode) & 0x8U) != 0;
}

// The longest frame header: 2 bytes, a 64-bit length and a masking key.
inline constexpr std::size_t kMaxHeaderSize = 14;
// The largest payload of a control frame.
inline constexpr std::size_t kMaxControlPayload = 125;

using MaskKey = std::array<std::byte, 4>;

// Close codes (RFC 6455 §7.4.1). 1005, 1006 and 1015 are never sent: they describe a close
// without a code, a connection lost without a close frame, and a failed TLS handshake.
inline constexpr std::uint16_t kCloseNormal = 1000;
inline constexpr std::uint16_t kCloseGoingAway = 1001;
inline constexpr std::uint16_t kCloseProtocolError = 1002;
inline constexpr std::uint16_t kCloseUnsupportedData = 1003;
inline constexpr std::uint16_t kCloseNoStatus = 1005;
inline constexpr std::uint16_t kCloseAbnormal = 1006;
inline constexpr std::uint16_t kCloseInvalidPayload = 1007;
inline constexpr std::uint16_t kClosePolicyViolation = 1008;
inline constexpr std::uint16_t kCloseMessageTooBig = 1009;
inline constexpr std::uint16_t kCloseMandatoryExtension = 1010;
inline constexpr std::uint16_t kCloseInternalError = 1011;
inline constexpr std::uint16_t kCloseServiceRestart = 1012;
inline constexpr std::uint16_t kCloseTryAgainLater = 1013;
inline constexpr std::uint16_t kCloseBadGateway = 1014;

// Whether `code` may appear in a close frame: 1000-1003, 1007-1014 (registered with IANA), and
// 3000-4999 (libraries and applications).
[[nodiscard]] constexpr bool is_valid_close_code(std::uint16_t code) noexcept {
    return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014) ||
           (code >= 3000 && code <= 4999);
}

struct FrameOptions {
    // false for every frame of a fragmented message but the last.
    bool fin = true;
    // Masks the payload (frames a client sends).
    std::optional<MaskKey> mask = std::nullopt;
};

// Writes the header of a frame with a payload of `size` bytes; returns its length (2..14).
DEGITX_API std::size_t write_header(Opcode opcode, std::uint64_t size, const FrameOptions& options,
                                    std::span<char, kMaxHeaderSize> out) noexcept;

// XORs `data` with `key` (masking and unmasking are the same), for data that starts `offset`
// bytes into the payload, so a payload can be masked in pieces.
DEGITX_API void apply_mask(std::span<char> data, const MaskKey& key,
                           std::uint64_t offset = 0) noexcept;

// Appends a whole frame: the header and the payload, masked with options.mask. The caller
// keeps control frames within kMaxControlPayload and unfragmented (checked in debug builds).
DEGITX_API void append_frame(std::string& out, Opcode opcode, std::string_view payload,
                             const FrameOptions& options = {});

// Appends a close frame with `code` and `reason` (UTF-8, at most 123 bytes). Errc::invalid_argument
// for a code that may not be sent, or a reason that is too long or not UTF-8.
[[nodiscard]] DEGITX_API Status append_close(std::string& out, std::uint16_t code,
                                             std::string_view reason = {},
                                             std::optional<MaskKey> mask = std::nullopt);

} // namespace degitx::ws
