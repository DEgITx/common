#pragma once

// ChaCha20-Poly1305 (RFC 8439 §2.8): authenticated encryption with associated data.
//
//   crypto::ChaCha20Poly1305 aead(key);
//   std::vector<std::byte> sealed(message.size() + crypto::ChaCha20Poly1305::kTagSize);
//   aead.seal(nonce, header, message, sealed);            // ciphertext, then the 16-byte tag
//
//   std::vector<std::byte> opened(sealed.size() - crypto::ChaCha20Poly1305::kTagSize);
//   if (!aead.open(nonce, header, sealed, opened)) { ... } // forged, corrupted, wrong key/nonce
//
// In place: seal() may write over its plaintext (output.data() == plaintext.data(), with room
// for the tag after it) and open() over its ciphertext (output.data() == ciphertext.data()).
// Otherwise the output must not overlap the inputs.
//
// A nonce must never be used twice with one key: that reveals the XOR of the two plaintexts
// and lets an attacker forge messages. A counter (Noise, TLS 1.3) or random nonces with
// rotation of the key well before 2^32 messages are the usual ways.
//
// open() checks the tag before it decrypts anything: on failure it returns false and writes
// nothing, so unauthenticated plaintext is never released. The check takes the same time
// wherever the tags differ. A message is at most 2^38 - 64 bytes (256 GiB, the cipher's
// counter); longer ones abort (DEGITX_CHECK).
//
// The object keeps the key and wipes it on destruction; it cannot be copied. seal() and open()
// are const and keep no state between calls, so one object may be used from several threads.

#include <degitx/core/export.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace degitx::crypto {

class ChaCha20Poly1305 {
public:
    static constexpr std::size_t kKeySize = 32;
    static constexpr std::size_t kNonceSize = 12;
    static constexpr std::size_t kTagSize = 16;

    DEGITX_API explicit ChaCha20Poly1305(std::span<const std::byte, kKeySize> key) noexcept;
    ChaCha20Poly1305(const ChaCha20Poly1305&) = delete;
    ChaCha20Poly1305& operator=(const ChaCha20Poly1305&) = delete;
    ChaCha20Poly1305(ChaCha20Poly1305&&) = delete;
    ChaCha20Poly1305& operator=(ChaCha20Poly1305&&) = delete;
    DEGITX_API ~ChaCha20Poly1305();

    // Encrypts `plaintext` and authenticates it with `aad`: `output` (plaintext.size() +
    // kTagSize bytes) receives the ciphertext followed by the tag.
    DEGITX_API void seal(std::span<const std::byte, kNonceSize> nonce,
                         std::span<const std::byte> aad, std::span<const std::byte> plaintext,
                         std::span<std::byte> output) const noexcept;

    // Checks and decrypts `ciphertext` (the sealed message: ciphertext followed by the tag)
    // into `output` (ciphertext.size() - kTagSize bytes). False, with nothing written, when
    // the message or `aad` was not sealed with this key and nonce, or is shorter than a tag.
    [[nodiscard]] DEGITX_API bool open(std::span<const std::byte, kNonceSize> nonce,
                                       std::span<const std::byte> aad,
                                       std::span<const std::byte> ciphertext,
                                       std::span<std::byte> output) const noexcept;

private:
    std::array<std::byte, kKeySize> key_{};
};

} // namespace degitx::crypto
