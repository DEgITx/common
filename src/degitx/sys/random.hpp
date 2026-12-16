#pragma once

// Cryptographically secure random bytes from the OS.
//
//   std::array<std::byte, 32> key;
//   sys::secure_random(key);
//   Xoshiro256PlusPlus rng(sys::secure_random_u64());   // an unpredictable seed
//
// Sources: BCryptGenRandom (Windows), getrandom (Linux and Android, /dev/urandom on kernels
// without it), arc4random_buf (Apple). All of them block only until the OS pool is first
// seeded at boot. A failure means the process has no source of randomness at all, which no
// caller can handle: it is a checked failure (DEGITX_CHECK), not an Error.
// Use it for keys, tokens and unguessable ids; for simulations and sampling use a seeded
// Xoshiro256PlusPlus (core/random.hpp). Thread-safe.

#include <degitx/core/export.hpp>

#include <cstddef>
#include <cstdint>
#include <span>

namespace degitx::sys {

DEGITX_API void secure_random(std::span<std::byte> out);
[[nodiscard]] DEGITX_API std::uint64_t secure_random_u64();

} // namespace degitx::sys
