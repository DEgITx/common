#pragma once

// Private: the ChaCha20 block function, shared by ChaCha20 and ChaCha20Poly1305.

#include <array>
#include <cstddef>
#include <cstdint>

namespace degitx::crypto::detail {

using ChaChaState = std::array<std::uint32_t, 16>;

// The initial state (RFC 8439 §2.3): constants, key, block counter, nonce.
void chacha20_init(ChaChaState& state, const std::byte* key, const std::byte* nonce,
                   std::uint32_t counter) noexcept;

// XORs `blocks` keystream blocks into `input`, starting at the counter in state[12], with the
// fastest implementation on this machine. `input` and `output` are the same or do not overlap.
void chacha20_xor(const ChaChaState& state, const std::byte* input, std::byte* output,
                  std::size_t blocks) noexcept;

// One keystream block, the one of the counter in state[12].
void chacha20_keystream(const ChaChaState& state, std::byte* block) noexcept;

// The keystream blocks of counters state[12] to state[12] + count - 1, count from 1 to 4, into
// `blocks` (room for 4 blocks): one 4-way vector call where the CPU has SSE2 or NEON, which costs
// less than two scalar blocks. For the short messages of an AEAD, whose block 0 is the Poly1305
// key.
void chacha20_keystream_up_to_4(const ChaChaState& state, std::byte* blocks,
                                std::size_t count) noexcept;

} // namespace degitx::crypto::detail
