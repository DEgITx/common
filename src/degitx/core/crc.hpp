#pragma once

// CRC-32 checksums.
//
//   crc32    IEEE 802.3 / zlib / PNG / gzip polynomial (0x04C11DB7, reflected 0xEDB88320).
//   crc32c   Castagnoli polynomial (0x1EDC6F41, reflected 0x82F63B78): iSCSI, ext4, SCTP.
//
// Both follow the zlib convention: pass the previous result to continue a checksum, so
// crc32(b, crc32(a)) == crc32(a + b); the checksum of nothing is 0.
// crc32("123456789") == 0xCBF43926, crc32c("123456789") == 0xE3069283.
//
// Implementation: hardware instructions where the CPU has them (SSE4.2 for crc32c on x64;
// ARMv8 CRC32 for both on arm64), detected once at run time; slicing-by-8 tables otherwise.
// Thread-safe; no allocation.

#include <degitx/core/export.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <type_traits>

namespace degitx {

[[nodiscard]] DEGITX_API std::uint32_t crc32(std::span<const std::byte> data,
                                             std::uint32_t crc = 0) noexcept;
[[nodiscard]] DEGITX_API std::uint32_t crc32c(std::span<const std::byte> data,
                                              std::uint32_t crc = 0) noexcept;

[[nodiscard]] inline std::uint32_t crc32(std::string_view data, std::uint32_t crc = 0) noexcept {
    return crc32(std::as_bytes(std::span{data.data(), data.size()}), crc);
}
[[nodiscard]] inline std::uint32_t crc32c(std::string_view data, std::uint32_t crc = 0) noexcept {
    return crc32c(std::as_bytes(std::span{data.data(), data.size()}), crc);
}

// (pointer, length) is deliberately not a call form: it would silently bind as
// (std::string_view{pointer}, crc). Pass std::string_view{pointer, length} or a span.
template <class Pointer, class Integer>
    requires std::is_pointer_v<Pointer> && std::integral<Integer>
std::uint32_t crc32(Pointer, Integer) = delete;
template <class Pointer, class Integer>
    requires std::is_pointer_v<Pointer> && std::integral<Integer>
std::uint32_t crc32c(Pointer, Integer) = delete;

namespace detail {

// The table-driven implementations, always available; exposed for tests and benchmarks.
[[nodiscard]] DEGITX_API std::uint32_t crc32_portable(std::span<const std::byte> data,
                                                      std::uint32_t crc) noexcept;
[[nodiscard]] DEGITX_API std::uint32_t crc32c_portable(std::span<const std::byte> data,
                                                       std::uint32_t crc) noexcept;

// Whether crc32 / crc32c use hardware instructions on this machine.
[[nodiscard]] DEGITX_API bool crc32_is_hardware() noexcept;
[[nodiscard]] DEGITX_API bool crc32c_is_hardware() noexcept;

} // namespace detail
} // namespace degitx
