# 0009. Cryptographic primitives: own portable SHA family, generic HMAC/HKDF, explicit wiping

Status: Accepted
Date: 2026-12-13

## Context
Stage 5b adds `degitx::crypto`. Its users:
- `ws` needs SHA-1 for the handshake key;
- librats needs SHA-1 for BitTorrent v1 info-hashes and pieces, and SHA-256 with HMAC and HKDF
  for its Noise handshake;
- `tls` (stage 5c) and `http` may need hashes outside OpenSSL, for example for cache keys.

The open questions were:
- **Where the code comes from.** The `tls` component is optional (OpenSSL), but hashing is
  needed in builds without it, so `crypto` cannot be a thin OpenSSL wrapper. librats carries
  portable SHA-2 code (noise-c lineage, MIT) and its own SHA-1. That SHA-1 is defective (PLAN
  appendix A): it does one call per byte, and its shift of a promoted `uint8_t` is undefined
  behaviour.
- **What the API is.** librats has a C API per hash and an HMAC/HKDF fixed to SHA-256.
- **How secrets are handled.** Key material is left in stack buffers and in freed memory, and
  a plain `memset` before a scope ends may be removed by the optimizer.
- **Hardware acceleration.** x64 SHA-NI and the ARMv8 SHA1/SHA2 instructions are up to ten
  times faster for SHA-256.

## Decision
1. **SHA-1, SHA-256 and SHA-512 are written for this library from FIPS 180-4.**
   - There is no dependency, and they are available in every build.
   - The algorithms are public; no ported code, so no third-party notice.
   - SHA-256 round constants are generated from their definition, not copied.
2. **One shape for every hash.**
   - Each hash is a small, trivially copyable class: `update(span | string_view)`, `finish()`
     returning a `std::array<std::byte, N>` digest, `reset()`, and a static `hash()`.
   - `finish()` also resets the object, so one object serves message after message.
   - Copying an object forks the computation in progress.
   - Whole blocks are compressed straight from the caller's buffer. Only a partial block is
     copied.
3. **HMAC and HKDF are templates over a `HashFunction` concept.**
   - `Hmac<Hash>` absorbs the padded key into two hash states once. Each further message
     costs only its own blocks plus two finishing blocks.
   - `hkdf_extract`, `hkdf_expand` and `hkdf` follow RFC 5869.
   - Asking for more than 255 × HashLen bytes is `Errc::invalid_argument`, and nothing is
     written. That is the only failure.
4. **Secrets are wiped explicitly; comparisons of secrets are constant-time.**
   - `secure_zero` cannot be optimized away: GCC and Clang get a `memset` followed by an
     assembly memory barrier; MSVC gets volatile stores.
   - `Hmac` wipes its keyed states on destruction. HKDF wipes its PRK and its intermediate
     blocks. `finish()` wipes the buffered message tail.
   - Plain hash objects do not wipe on destruction: they usually hash public data.
   - `constant_time_equal` runs in time that depends only on the length. Different lengths
     are unequal at once, because lengths are not secret.
5. **Hardware SHA comes later, behind the same API.**
   - It will be selected at run time through core's CPU feature detection, as `crc32c`
     already is.
   - The portable code stays as the fallback and as the reference in tests.
   - Done 2026-12-16 for SHA-1 and SHA-256 (x86 SHA-NI, ARMv8 SHA-1/SHA-256 on arm64), when
     librats moved onto `crypto`: the portable SHA-256 was 10% slower than the noise-c code it
     replaced with GCC and Clang. SHA-256 now runs at 3.75 GiB/s on the machine below (CNG:
     3.67 GiB/s); see `docs/components/crypto.md`.

## Consequences
- Every build can hash, and `ws` and librats need no OpenSSL.
- Throughput is that of good portable C++, measured with MSVC release on a 3.9 GHz x64:

  | Hash | Throughput |
  |---|---|
  | SHA-1 | ~575 MiB/s |
  | SHA-256 | ~315 MiB/s |
  | SHA-512 | ~475 MiB/s |

  Windows CNG reaches 3.7 GiB/s for SHA-256 on the same machine, because it uses SHA-NI.
  Bulk SHA-256 should use the hardware path when it lands; until then, a consumer hashing
  gigabytes may prefer OpenSSL where `tls` is enabled.
- SHA-1 is documented as legacy-only: for protocols that require it, never for new designs.
- Not in this stage:
  - SHA-224 and SHA-384;
  - AEAD, X25519 and BLAKE2 (they come with the librats migration; done 2026-12-17, ADR 0021);
  - a CSPRNG: `sys::secure_random` already provides random bytes.
