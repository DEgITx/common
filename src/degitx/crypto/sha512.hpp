#pragma once

// SHA-512 (FIPS 180-4). Same interface and rules as Sha256 (see sha256.hpp).
//
// Faster than SHA-256 on 64-bit CPUs without SHA instructions (80 rounds over 128-byte blocks
// of 64-bit words); the digest is 64 bytes.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace degitx::crypto {

class Sha512 {
public:
    static constexpr std::size_t kDigestSize = 64;
    static constexpr std::size_t kBlockSize = 128;
    using Digest = std::array<std::byte, kDigestSize>;

    Sha512() noexcept = default;

    DEGITX_API void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept {
        update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    [[nodiscard]] DEGITX_API Digest finish() noexcept;

    void reset() noexcept { *this = Sha512{}; }

    [[nodiscard]] DEGITX_API static Digest hash(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static Digest hash(std::string_view data) noexcept {
        return hash(std::as_bytes(std::span{data.data(), data.size()}));
    }

private:
    std::array<std::uint64_t, 8> state_{0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b,
                                        0xa54ff53a5f1d36f1, 0x510e527fade682d1, 0x9b05688c2b3e6c1f,
                                        0x1f83d9abfb41bd6b, 0x5be0cd19137e2179};
    std::uint64_t length_ = 0; // bytes absorbed; the 128-bit length field is derived from it
    std::size_t buffered_ = 0;
    std::array<std::byte, kBlockSize> buffer_{};
};

} // namespace degitx::crypto
