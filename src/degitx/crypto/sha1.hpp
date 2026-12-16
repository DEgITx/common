#pragma once

// SHA-1 (FIPS 180-4). Same interface and rules as Sha256 (see sha256.hpp).
//
// SHA-1 is broken for collision resistance: use it only where a protocol demands it
// (WebSocket handshake keys, BitTorrent v1 info-hashes and pieces, legacy formats), never
// for signatures, certificates or new designs.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace degitx::crypto {

class Sha1 {
public:
    static constexpr std::size_t kDigestSize = 20;
    static constexpr std::size_t kBlockSize = 64;
    using Digest = std::array<std::byte, kDigestSize>;

    Sha1() noexcept = default;

    DEGITX_API void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept {
        update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    [[nodiscard]] DEGITX_API Digest finish() noexcept;

    void reset() noexcept { *this = Sha1{}; }

    [[nodiscard]] DEGITX_API static Digest hash(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static Digest hash(std::string_view data) noexcept {
        return hash(std::as_bytes(std::span{data.data(), data.size()}));
    }

private:
    std::array<std::uint32_t, 5> state_{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    std::uint64_t length_ = 0;
    std::size_t buffered_ = 0;
    std::array<std::byte, kBlockSize> buffer_{};
};

namespace detail {

// As sha256_compress: the compression function as Sha1 runs it here, and the portable one.
DEGITX_API void sha1_compress(std::array<std::uint32_t, 5>& state,
                              std::span<const std::byte> blocks) noexcept;
DEGITX_API void sha1_compress_portable(std::array<std::uint32_t, 5>& state,
                                       std::span<const std::byte> blocks) noexcept;
// Whether Sha1 uses SHA instructions on this machine.
[[nodiscard]] DEGITX_API bool sha1_is_hardware() noexcept;

} // namespace detail

} // namespace degitx::crypto
