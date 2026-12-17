#pragma once

// ChaCha20 (RFC 8439 §2.4): the stream cipher, with the 96-bit nonce and 32-bit block counter.
//
//   crypto::ChaCha20 cipher(key, nonce);          // block counter 0 unless given
//   cipher.apply(data);                           // encrypts or decrypts in place
//   cipher.apply(input, output);                  // or into another buffer of the same size
//
// apply() XORs the keystream into the data and continues where the last call stopped, so any
// split of a message gives the same result. One (key, nonce) pair must never encrypt two
// messages: use ChaCha20Poly1305 for messages, which also authenticates them. The keystream
// ends after 2^32 blocks (256 GiB) per nonce; asking for more aborts in every build
// (DEGITX_CHECK), never wraps around to reuse the keystream.
//
// Uses AVX2 or SSE2 on x86 and x64, and NEON on arm, where the CPU has them; portable code
// otherwise. The object holds the key schedule and wipes it on destruction; it cannot be
// copied (two copies would produce the same keystream). Thread-safety: none.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace degitx::crypto {

class ChaCha20 {
public:
    static constexpr std::size_t kKeySize = 32;
    static constexpr std::size_t kNonceSize = 12;
    static constexpr std::size_t kBlockSize = 64;

    DEGITX_API ChaCha20(std::span<const std::byte, kKeySize> key,
                        std::span<const std::byte, kNonceSize> nonce,
                        std::uint32_t counter = 0) noexcept;
    ChaCha20(const ChaCha20&) = delete;
    ChaCha20& operator=(const ChaCha20&) = delete;
    ChaCha20(ChaCha20&&) = delete;
    ChaCha20& operator=(ChaCha20&&) = delete;
    DEGITX_API ~ChaCha20();

    // XORs the keystream into `input` and writes the result to `output`. Requires
    // output.size() == input.size(); the two are the same buffer or do not overlap.
    DEGITX_API void apply(std::span<const std::byte> input, std::span<std::byte> output) noexcept;
    void apply(std::span<std::byte> data) noexcept { apply(data, data); }

private:
    std::array<std::uint32_t, 16> state_{}; // state_[12] is the next block's counter
    std::uint64_t blocks_left_;             // until the 32-bit counter would wrap
    std::array<std::byte, kBlockSize> keystream_{};
    std::size_t keystream_used_ = kBlockSize; // bytes of keystream_ already applied
};

namespace detail {

// The block function's XOR over whole blocks, `input.size()` a multiple of 64, starting at the
// block counter in state[12], with the implementation ChaCha20 uses on this machine and with the
// portable one. Exposed for tests, which check the two against each other, and benchmarks.
DEGITX_API void chacha20_xor_blocks(const std::array<std::uint32_t, 16>& state,
                                    std::span<const std::byte> input,
                                    std::span<std::byte> output) noexcept;
DEGITX_API void chacha20_xor_blocks_portable(const std::array<std::uint32_t, 16>& state,
                                             std::span<const std::byte> input,
                                             std::span<std::byte> output) noexcept;
// The vector instructions ChaCha20 uses on this machine: "avx2", "sse2", "neon" or "portable".
[[nodiscard]] DEGITX_API const char* chacha20_implementation() noexcept;

} // namespace detail

} // namespace degitx::crypto
