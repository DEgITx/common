#pragma once

// Private: what ChaCha20Poly1305 needs from Poly1305 beyond its public API.

#include <degitx/crypto/poly1305.hpp>

#include <cstddef>
#include <span>

namespace degitx::crypto::detail {

// The Poly1305 tag of RFC 8439 §2.8's MAC input, aad | pad16 | ciphertext | pad16 |
// le64(aad length) | le64(ciphertext length), without copying it together. Wipes what it used.
[[nodiscard]] Poly1305::Tag poly1305_aead_tag(std::span<const std::byte, 32> key,
                                              std::span<const std::byte> aad,
                                              std::span<const std::byte> ciphertext) noexcept;

} // namespace degitx::crypto::detail
