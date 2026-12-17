# 0021. Ciphers and key agreement: X25519, ChaCha20-Poly1305 and BLAKE2 from the RFCs, vector kernels chosen at run time

Status: Accepted
Date: 2026-12-17

## Context
librats encrypts every peer connection with Noise_XX_25519_ChaChaPoly_SHA256. Its primitives
were copies of third-party C code: curve25519-donna (BSD-3-Clause), poly1305-donna, and the
ChaCha20 and BLAKE2 code of noise-c, each renamed behind a `rats_` prefix so a static build
could not collide with another copy. The hashes, HMAC and HKDF moved to `crypto` in ADR 0009;
the rest of the stack is what plan item 13g moves.

The questions were:
- **Where the code comes from.** Keeping the C copies keeps their notices, their symbol
  prefixes and their speed: the 32-bit curve25519-donna takes 82 µs per X25519 on a 64-bit
  machine, and the scalar ChaCha20 runs at 0.9 GB/s, where vector code reaches several.
- **What the API is.** The C functions take raw pointers and return lengths with a sentinel
  for failure (`SIZE_MAX` from decrypt), and leave key material on the stack.
- **What a failure means.** An AEAD that releases plaintext before the tag is checked, an
  X25519 that silently returns zeros for a small-order key, a stream cipher whose 32-bit block
  counter wraps: each is a known way for a protocol built on top to fail open.
- **How to know it is right.** A primitive that differs from another implementation in one
  case in a million breaks interoperability; one with a secret-dependent branch leaks keys.

## Decision
1. **Written for this library from the specifications**, as the SHA family was: X25519 from
   RFC 7748, ChaCha20, Poly1305 and the AEAD from RFC 8439, BLAKE2s and BLAKE2b from RFC 7693.
   No ported code, so no third-party notice; librats drops three.
2. **Arithmetic per CPU, chosen at compile time by measurement:**
   - X25519: the field in five 51-bit limbs with 64 × 64 → 128 multiplies on x64, in ten limbs
     of 26 and 25 bits with 32 × 32 → 64 multiplies everywhere else;
   - Poly1305: two 64-bit words and a few bits (four 64 × 64 multiplies per block: the clamped
     `r1` is a multiple of 4, so the high terms fold back through `5 r1 / 4`) on x64, five
     26-bit limbs everywhere else;
   - arm64 takes the 32-bit forms because they measured faster on an Android phone's big core
     (X25519 129 against 179 µs, Poly1305 973 against 835 MiB/s): its 32 × 32 → 64 products fuse
     into multiply-adds, the 64 × 64 → 128 ones need a separate high-half multiply. Apple's
     cores were not measured;
   - the 128-bit sums are `unsigned __int128` with GCC and Clang, `_umul128` / `_addcarry_u64`
     pairs with MSVC (`crypto/platform/uint128.hpp`).
   Both variants are compiled everywhere and exported under `detail` (`x25519_radix51` /
   `x25519_radix25`, `poly1305_radix64` / `poly1305_radix26`), and tests compare them, so both
   are exercised on every CI machine.
3. **ChaCha20 vector kernels chosen at run time**, as the SHA kernels are (ADR 0009 §5): eight
   blocks at a time with AVX2 (detected, with the OS's YMM state, through core's
   `cpu_features()`), four with SSE2 (the x64 baseline, and x86 built for SSE2), four with NEON
   on arm (arm64, and armv7 built for NEON). Each vector holds one state word of consecutive
   blocks, so the rounds are the scalar ones, and a transposition at the end turns words back
   into blocks. The portable kernel is the fallback and the tests' reference.
4. **The API states its failure modes:**
   - `ChaCha20Poly1305::open()` checks the tag before it decrypts anything and returns `bool`;
     on failure nothing is written, so no unauthenticated plaintext is ever released. The tag
     comparison is `constant_time_equal`. A message shorter than a tag is a failure, not a
     precondition.
   - `X25519::shared_secret()` returns `Result` and fails with `Errc::invalid_argument` when the
     result is all zeros (a small-order peer key, RFC 7748 §6.1). `X25519::multiply()` is the
     raw function for protocols that must not abort there. Private keys are clamped inside, so
     any 32 random bytes are a key.
   - `ChaCha20` is the IETF variant (96-bit nonce, 32-bit counter); asking for keystream past
     2^32 blocks of one nonce aborts in every build (`DEGITX_CHECK`) instead of wrapping into
     keystream already used. The AEAD caps a message at 2^38 − 64 bytes the same way.
   - `Poly1305` is a one-time authenticator: `finish()` spends the object (asserted).
5. **Key material is wiped:** `ChaCha20`, `Poly1305` and `ChaCha20Poly1305` hold keys, wipe them
   on destruction and cannot be copied (a copied cipher would repeat its keystream). The AEAD
   keeps no state between calls: `seal()` and `open()` are `const`, and one object may serve
   several threads. BLAKE2 objects are hashes, so they keep the SHA classes' shape (trivially
   copyable, usable as `Hmac<Blake2s>` and in `hkdf`, which Noise's BLAKE2 suites need) and do
   not wipe themselves; a keyed one is wiped with `secure_zero_object()`, which becomes public
   for that, and the one-shot `mac()` wipes what it used. With MSVC on x86 and x64,
   `secure_zero` becomes one `rep stosb` (what Windows' `RtlSecureZeroMemory` relies on), several
   times faster than the volatile byte loop for the 32–300 bytes of a key schedule.
6. **Constant time by construction:** no branch and no memory index depends on a key, a scalar
   or a message. The X25519 ladder always runs 255 steps and swaps with masks; Poly1305 and the
   field code select with masks; BLAKE2's message schedule is resolved at compile time.
7. **Verified against independent answers:** the RFC test vectors (RFC 8439 appendix A
   extracted mechanically from the RFC text and checked against OpenSSL before use, RFC 7748
   §5.2 and §6.1, RFC 7693 appendices A, B and E), Project Wycheproof's X25519 and
   ChaCha20-Poly1305 vectors (Apache-2.0, converted to C++ initializer lists by a script kept
   next to them, so the tests need no files at run time and run on devices), comparisons
   between kernels and between word sizes from random states, and a `cipher` fuzz target.

## Consequences
- librats sheds curve25519-donna, poly1305-donna and the noise-c copies with their notices;
  its effective license is MIT.
- Speed against the noise-c code librats carried, measured in one binary (librats'
  `bench_crypto`), MSVC release on the same performance core: ChaCha20 ×4.8 (AVX2), Poly1305
  ×2.1, ChaCha20-Poly1305 ×3.4 on 8 KiB and +12 % on a 64-byte message, X25519 ×2.55, BLAKE2s
  +25 %, BLAKE2b +19 %; on an Android phone (arm64 / armv7) every row is faster as well or at
  parity (Poly1305 on armv7). See `docs/components/crypto.md` for the table.
- A short message (up to three blocks) gets its Poly1305 key and its keystream from one 4-block
  vector call (from two blocks with SSE2, three with NEON), and each `seal()` / `open()` wipes its secrets in one or two calls: the first
  version, with two scalar blocks and a dozen wipes per message, was 14–34 % slower than noise-c
  at 64 bytes, the size most transport messages have.
- Not in this step: Ed25519 signatures, XChaCha20, AES-GCM (OpenSSL through `tls` covers TLS),
  and vector kernels for Poly1305 and BLAKE2.
