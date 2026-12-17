#pragma once

// X25519 (RFC 7748): Diffie-Hellman over Curve25519.
//
//   std::array<std::byte, 32> private_key;                   // 32 random bytes
//   sys::secure_random(private_key);
//   const crypto::X25519::Key public_key = crypto::X25519::public_key(private_key);
//
//   DEGITX_TRY_ASSIGN(const auto shared, crypto::X25519::shared_secret(private_key, peer_key));
//   ... derive keys from `shared` (HKDF), then wipe it
//
// Any 32 bytes are a private key: the functions clamp the scalar as RFC 7748 §5 says, so the
// caller need not (clamping an already clamped key changes nothing). Public keys are taken as
// RFC 7748 §5 says too: the top bit is ignored and values from p to 2^255 - 1 are accepted
// (reduced). shared_secret() fails when the peer's key has small order, which makes the result
// all zeros whatever our key is (RFC 7748 §6.1); a protocol that must not abort on that (Noise
// allows either) can call multiply().
//
// Constant time: no branch and no memory access depends on the private key; the ladder always
// runs its 255 steps. Thread-safe (no state). Results are secrets: wipe them (secure_zero) after
// use.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <array>
#include <cstddef>
#include <span>

namespace degitx::crypto {

class X25519 {
public:
    static constexpr std::size_t kKeySize = 32;
    using Key = std::array<std::byte, kKeySize>;

    // The public key of `private_key`: X25519(private_key, 9).
    [[nodiscard]] DEGITX_API static Key
    public_key(std::span<const std::byte, kKeySize> private_key) noexcept;

    // The shared secret X25519(private_key, peer_public_key). Errc::invalid_argument when it is
    // all zeros, i.e. the peer's key has small order.
    [[nodiscard]] DEGITX_API static Result<Key>
    shared_secret(std::span<const std::byte, kKeySize> private_key,
                  std::span<const std::byte, kKeySize> peer_public_key);

    // The function X25519(scalar, u) of RFC 7748 §5 itself, without the check.
    [[nodiscard]] DEGITX_API static Key multiply(std::span<const std::byte, kKeySize> scalar,
                                                 std::span<const std::byte, kKeySize> u) noexcept;
};

namespace detail {

// X25519 with each field representation, whatever this machine uses: five 51-bit limbs (x64)
// and ten limbs of 25.5 bits (everywhere else). Tests check the two against each other, so both
// are exercised on every CI machine.
[[nodiscard]] DEGITX_API X25519::Key x25519_radix51(std::span<const std::byte, 32> scalar,
                                                    std::span<const std::byte, 32> u) noexcept;
[[nodiscard]] DEGITX_API X25519::Key x25519_radix25(std::span<const std::byte, 32> scalar,
                                                    std::span<const std::byte, 32> u) noexcept;

} // namespace detail

} // namespace degitx::crypto
