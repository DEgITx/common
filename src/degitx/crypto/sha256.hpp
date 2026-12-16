#pragma once

// SHA-256 (FIPS 180-4).
//
//   const crypto::Sha256::Digest digest = crypto::Sha256::hash("abc");
//
//   crypto::Sha256 hash;                 // incremental: any split of the input gives
//   hash.update(header);                 // the same digest
//   hash.update(body);
//   const crypto::Sha256::Digest digest = hash.finish();
//
// finish() returns the digest and resets the object for the next message; it also wipes the
// buffered tail of the message. update() accepts any amount, including none.
// Thread-safety: none (one object per thread); objects are cheap to copy, which forks the
// computation (HMAC keeps keyed states this way).
//
// Uses the CPU's SHA instructions where it has them (SHA-NI on x86 and x64, the ARMv8 SHA-256
// instructions on arm64), detected once at run time; portable code otherwise.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace degitx::crypto {

class Sha256 {
public:
    static constexpr std::size_t kDigestSize = 32;
    static constexpr std::size_t kBlockSize = 64;
    using Digest = std::array<std::byte, kDigestSize>;

    Sha256() noexcept = default;

    DEGITX_API void update(std::span<const std::byte> data) noexcept;
    void update(std::string_view data) noexcept {
        update(std::as_bytes(std::span{data.data(), data.size()}));
    }

    [[nodiscard]] DEGITX_API Digest finish() noexcept;

    // Starts a new message, dropping what was absorbed.
    void reset() noexcept { *this = Sha256{}; }

    [[nodiscard]] DEGITX_API static Digest hash(std::span<const std::byte> data) noexcept;
    [[nodiscard]] static Digest hash(std::string_view data) noexcept {
        return hash(std::as_bytes(std::span{data.data(), data.size()}));
    }

private:
    std::array<std::uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::uint64_t length_ = 0; // bytes absorbed
    std::size_t buffered_ = 0; // bytes waiting in buffer_
    std::array<std::byte, kBlockSize> buffer_{};
};

namespace detail {

// The compression function over whole blocks (`blocks.size()` a multiple of kBlockSize), with
// the implementation Sha256 uses on this machine and with the portable one. Exposed for tests,
// which check the two against each other from arbitrary states, and for benchmarks.
DEGITX_API void sha256_compress(std::array<std::uint32_t, 8>& state,
                                std::span<const std::byte> blocks) noexcept;
DEGITX_API void sha256_compress_portable(std::array<std::uint32_t, 8>& state,
                                         std::span<const std::byte> blocks) noexcept;
// Whether Sha256 uses SHA instructions on this machine.
[[nodiscard]] DEGITX_API bool sha256_is_hardware() noexcept;

} // namespace detail

} // namespace degitx::crypto
