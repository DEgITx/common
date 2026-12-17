# degitx::crypto

Hashes (SHA-1, SHA-256, SHA-512, BLAKE2s, BLAKE2b), HMAC, HKDF, the ChaCha20 cipher, the
Poly1305 authenticator, ChaCha20-Poly1305 authenticated encryption, X25519 key agreement,
constant-time comparison and wiping of secrets. No dependencies; available in every build.
SHA-1 and SHA-256 use the CPU's SHA instructions, ChaCha20 its vector instructions, where it has
them. Enough for a Noise_XX_25519_ChaChaPoly_SHA256 (or _BLAKE2s) handshake and transport.
Design decisions: [ADR 0009](../adr/0009-cryptographic-primitives.md) (hashes, HMAC, HKDF) and
[ADR 0021](../adr/0021-ciphers-and-key-agreement.md) (the rest).

| Header | Contents |
|---|---|
| `sha1.hpp` | `Sha1` (legacy protocols only) |
| `sha256.hpp` | `Sha256` |
| `sha512.hpp` | `Sha512` |
| `blake2.hpp` | `Blake2s`, `Blake2b` (keyed or not, any digest length) |
| `hmac.hpp` | `Hmac<Hash>`, the `HashFunction` concept |
| `hkdf.hpp` | `hkdf_extract`, `hkdf_expand`, `hkdf` |
| `chacha20.hpp` | `ChaCha20` (RFC 8439 stream cipher) |
| `poly1305.hpp` | `Poly1305` (one-time authenticator) |
| `chacha20_poly1305.hpp` | `ChaCha20Poly1305` (AEAD) |
| `x25519.hpp` | `X25519` (Diffie-Hellman) |
| `memory.hpp` | `secure_zero`, `secure_zero_object`, `constant_time_equal` |
| `crypto.hpp` | all of the above |

## Usage

```cpp
// One-shot and incremental hashing; the digest is std::array<std::byte, N>.
const crypto::Sha256::Digest digest = crypto::Sha256::hash("abc");
std::string text = hex_encode(digest);              // core/encoding.hpp

crypto::Sha256 hash;
hash.update(header);
hash.update(body);
const crypto::Sha256::Digest same = hash.finish();  // the object is reset for reuse

// Verify a MAC: compare in constant time, never with ==.
const auto expected = crypto::Hmac<crypto::Sha256>::compute(key, message);
if (!crypto::constant_time_equal(expected, received_tag)) {
    return Error{Errc::data_corrupted, "bad MAC"};
}

// Derive a key (RFC 5869).
std::array<std::byte, 32> session_key;
DEGITX_TRY(crypto::hkdf<crypto::Sha256>(salt, shared_secret, info, session_key));
...
crypto::secure_zero(session_key);

// Agree on a secret with a peer, then encrypt messages under a key derived from it.
std::array<std::byte, 32> private_key;
sys::secure_random(private_key);
const crypto::X25519::Key my_public = crypto::X25519::public_key(private_key);
DEGITX_TRY_ASSIGN(auto shared, crypto::X25519::shared_secret(private_key, peer_public));

const crypto::ChaCha20Poly1305 aead(session_key);
std::vector<std::byte> sealed(message.size() + crypto::ChaCha20Poly1305::kTagSize);
aead.seal(nonce, header, message, sealed);                // ciphertext, then the tag
std::vector<std::byte> opened(message.size());
if (!aead.open(nonce, header, sealed, opened)) { ... }    // forged or corrupted: nothing written
```

Data is `std::span<const std::byte>`. Text can be passed as `std::string_view`. For a
`std::vector<std::uint8_t>`, write `std::as_bytes(std::span{vector})`.

## Hashes

Every hash has the same shape:
- `kDigestSize`, `kBlockSize` and `Digest`;
- `update()`, which accepts any amount, including none;
- `finish()`, which returns the digest and resets the object;
- `reset()`, which drops the input so far;
- a static `hash()` for one-shot use.

The objects are small and trivially copyable. A copy forks the computation in progress:
hash a common prefix once, then copy the object for each continuation. `finish()` wipes the
buffered tail of the message. The objects are not thread-safe; use one per thread.

| Hash | Digest | Block | Use |
|---|---|---|---|
| `Sha256` | 32 B | 64 B | the default |
| `Sha512` | 64 B | 128 B | faster than SHA-256 on 64-bit CPUs without SHA instructions |
| `Sha1` | 20 B | 64 B | only where a protocol requires it: WebSocket keys, BitTorrent v1. Broken for collisions |
| `Blake2s` | 1–32 B | 64 B | fast everywhere, also on 32-bit CPUs; a MAC when keyed |
| `Blake2b` | 1–64 B | 128 B | faster than BLAKE2s on 64-bit CPUs; a MAC when keyed |

**BLAKE2** (RFC 7693) has the same shape plus a key and a digest length, both fixed at
construction: `Blake2s(key, 16)` is a keyed hash with a 16-byte digest (a different function,
not a truncation), written with `finish(span)`; `finish()` returning `Digest` needs the full
length. A keyed object restarts with the same key after `finish()`, so one object serves many
messages; `Blake2s::mac(key, data)` is the one-shot form. A keyed BLAKE2 is a MAC by itself: no
HMAC is needed (`Hmac<Blake2s>` works too, for protocols that specify it, as Noise does). Like the
SHA classes the objects are trivially copyable and do not wipe themselves: wipe one that holds a
secret key with `secure_zero_object()`. `mac()` wipes what it used.

Whole blocks are compressed straight from the caller's buffer; only partial blocks are
buffered.

**Hardware SHA.** `Sha1` and `Sha256` pick their compression function once, at the first use,
through core's CPU feature detection (as `crc32c` does):

| CPU | Kernel |
|---|---|
| x86 and x64 with SHA-NI (plus SSSE3, SSE4.1) | SHA extensions: Intel since Goldmont, Ice Lake (mobile), Rocket Lake / Alder Lake (desktop); AMD since Zen |
| arm64 with the ARMv8 SHA-1 / SHA-256 instructions (Linux, Android, Apple) | ARMv8 crypto extensions |
| anything else (older x86, 32-bit arm, MSVC on Windows arm64) | portable |

`Sha512` and BLAKE2 are portable everywhere. The instruction-set specific functions are compiled into the
same binary with target attributes; nothing changes in the build flags. `detail::sha1_compress`
/ `detail::sha256_compress` run the selected function, `*_compress_portable` the portable one,
and `detail::sha1_is_hardware()` / `sha256_is_hardware()` say which is in use (tests and
benchmarks).

## HMAC and HKDF

- **`Hmac<Hash>`** works with any type that models `HashFunction`.
  - The key is absorbed once into the inner and outer pad states, so a reused object costs
    only the message blocks plus two finishing blocks per tag.
  - `finish()` returns the tag and starts the next message with the same key; `reset()`
    drops a partial message.
  - Keys may have any length. Keys longer than a block are hashed first.
  - The keyed states are wiped on destruction. Copies and moves duplicate them.
- **HKDF** follows RFC 5869.
  - `hkdf_extract(salt, ikm)` returns the PRK. An empty salt is HashLen zero bytes.
  - `hkdf_expand(prk, info, out)` fills `out` completely.
  - `hkdf(salt, ikm, info, out)` does both and wipes the PRK.
  - An `out` longer than 255 × HashLen bytes is `Errc::invalid_argument`, and nothing is
    written. That is the only error.
  - `out` must not overlap the inputs.

## ChaCha20, Poly1305 and ChaCha20-Poly1305

- **`ChaCha20(key, nonce, counter = 0)`** is the RFC 8439 cipher: a 32-byte key, a 12-byte nonce
  and a 32-bit block counter. `apply(input, output)` (or `apply(data)` in place) XORs the
  keystream and continues where the last call stopped. One key and nonce must never encrypt two
  messages. Keystream past 2^32 blocks (256 GiB) of one nonce aborts in every build rather than
  wrapping.
- **`Poly1305(one_time_key)`** authenticates one message: `update()`, then `finish()`, which
  spends the object. Two tags under one key let an attacker forge others; ChaCha20-Poly1305
  derives a fresh key per message.
- **`ChaCha20Poly1305(key)`** is RFC 8439's AEAD.
  - `seal(nonce, aad, plaintext, out)` writes the ciphertext and the 16-byte tag (`out` is
    `plaintext.size() + kTagSize` bytes).
  - `open(nonce, aad, sealed, out)` checks the tag first and only then decrypts. On failure it
    returns `false` and writes nothing: unauthenticated plaintext never leaves it. A sealed
    message shorter than a tag is a failure.
  - Both work in place: `out` may start where the input starts (the tag goes after the
    ciphertext). Otherwise the buffers must not overlap.
  - `seal()` and `open()` are `const` and keep no state: one object serves any number of
    messages and threads. The nonce is the caller's (a counter, as in Noise and TLS 1.3).
  - At most 2^38 − 64 bytes per message.
- All three hold keys, wipe them on destruction and cannot be copied (a copied cipher would
  repeat its keystream).

**Vector kernels.** ChaCha20 picks its block function once, at the first use:

| CPU | Kernel |
|---|---|
| x86 and x64 with AVX2 (and an OS that saves the YMM registers) | 8 blocks at a time, AVX2 |
| other x64, x86 built for SSE2 | 4 blocks at a time, SSE2 |
| arm64, 32-bit arm built for NEON (Android armeabi-v7a), Clang or GCC | 4 blocks at a time, NEON |
| anything else (MSVC on Windows arm64 included) | portable |

Leftover blocks after the vector groups use the portable code.
`detail::chacha20_implementation()` names the kernel in use; `detail::chacha20_xor_blocks` and
`chacha20_xor_blocks_portable` run it and the portable one (tests, benchmarks). Poly1305 is
scalar: two 64-bit words with 64 × 64 → 128 multiplies on x64, five 26-bit limbs elsewhere
(arm64 included: see Performance) (`detail::poly1305_radix64` / `poly1305_radix26` run each).

## X25519

`X25519` is RFC 7748's Diffie-Hellman over Curve25519; keys and secrets are 32 bytes.
- `public_key(private_key)` is X25519(private_key, 9). Any 32 bytes are a private key: the
  scalar is clamped inside, so 32 bytes from `sys::secure_random` will do.
- `shared_secret(private_key, peer_public_key)` returns the shared secret, or
  `Errc::invalid_argument` when it is all zeros: the peer's key has small order, and the
  "secret" would be known to anyone (RFC 7748 §6.1). Feed the result to a KDF, then wipe it.
- `multiply(scalar, u)` is the raw function, for protocols that must not refuse anything.
- Public keys are read as RFC 7748 says: the top bit ignored, values from p to 2^255 − 1
  reduced.

The field arithmetic uses five 51-bit limbs on x64 and ten limbs of 25.5 bits elsewhere (arm64
included: see Performance) (`detail::x25519_radix51` / `x25519_radix25`). The ladder always runs its 255 steps and
swaps with masks.

## Constant time

No branch and no memory index depends on a key, a private scalar or a message in BLAKE2,
ChaCha20, Poly1305, the AEAD or X25519 (the SHA family has none either). Tags are compared with
`constant_time_equal`. What may depend on secrets is time that only depends on lengths, which
are not secret.

## Secrets in memory

- **`secure_zero(span)`** zeroes memory. Unlike a `memset` before the memory goes out of use,
  the compiler cannot remove it. **`secure_zero_object(object)`** does the same for a trivially
  copyable object (a hash state, a keyed BLAKE2 object).
- **`constant_time_equal(a, b)`** compares byte strings without a data-dependent early exit.
  - Use it for MACs, tokens and password hashes.
  - Strings of different lengths are unequal at once, because lengths are not secret.

Both are thread-safe and do not allocate.

## Performance

Measured with `degitx_bench_crypto`, release builds, pinned to one core.

| Operation | MSVC x64 (Intel Core Ultra 7 265KF) | Windows CNG, same machine | Android arm64 (phone, NDK clang) |
|---|---|---|---|
| SHA-1, 64 KiB | 3.36 GiB/s | 867 MiB/s | 1.30 GiB/s |
| SHA-256, 64 KiB | 3.75 GiB/s | 3.67 GiB/s | 1.05 GiB/s |
| SHA-256, 64 B message | 61 ns | 129 ns | 142 ns |
| SHA-1, 64 KiB, portable | 591 MiB/s | | 421 MiB/s |
| SHA-256, 64 KiB, portable | 318 MiB/s | | 195 MiB/s |
| SHA-512, 64 KiB | 480 MiB/s | 618 MiB/s | 279 MiB/s |
| HMAC-SHA256, 64 B, new key | 261 ns | | |
| HMAC-SHA256, 64 B, reused key | 126 ns | | |
| HKDF-SHA256, one 32-byte key | 505 ns | | |
| `constant_time_equal`, 32 B | 7.6 ns | | |

Ciphers, MAC and key agreement, same tool; the phone pinned to a big core (`taskset`):

| Operation | MSVC x64 (Core Ultra 7 265KF, performance core) | Android arm64 (NDK clang) | Android armv7 (same phone) |
|---|---|---|---|
| ChaCha20, 64 KiB | 3.89 GiB/s (AVX2) | 662 MiB/s (NEON) | 487 MiB/s (NEON) |
| ChaCha20, 64 KiB, portable | 896 MiB/s | 370 MiB/s | 286 MiB/s |
| Poly1305, 64 KiB | 3.74 GiB/s | 973 MiB/s | 609 MiB/s |
| ChaCha20-Poly1305 seal, 64 KiB | 1.84 GiB/s | 393 MiB/s | 270 MiB/s |
| ChaCha20-Poly1305 seal, 64 B | 200 ns | 545 ns | 775 ns |
| ChaCha20-Poly1305 open, 64 B | 180 ns | 466 ns | 683 ns |
| X25519 | 32 µs | 129 µs | 217 µs |
| BLAKE2s, 64 KiB | 843 MiB/s | 350 MiB/s | 303 MiB/s |
| BLAKE2b, 64 KiB | 1.35 GiB/s | 582 MiB/s | 126 MiB/s |

Against the noise-c code librats carried before (its `bench_crypto`, one binary, same core):
ChaCha20 ×4.8 / ×1.8 / ×2.0 (x64 / arm64 / armv7), Poly1305 ×2.1 / ×1.9 / parity,
ChaCha20-Poly1305 ×3.4 / ×1.9 / ×1.5 on 8 KiB and +12 % / +20 % / +8 % on 64 bytes, X25519
×2.55 / ×1.7 / ×1.9, BLAKE2s +25 % / +15 % / +37 %, BLAKE2b +19 % / +12 % / +14 %.

Which arithmetic is faster depends on the CPU, and was measured rather than assumed: 64-bit words
win on x64 (X25519 32 against 71 µs, Poly1305 3.74 against 1.75 GiB/s), the 26/25.5-bit limbs on
the phone's arm64 cores (129 against 179 µs, 973 against 835 MiB/s), where 32 × 32 → 64 products
fuse into multiply-adds and the 64 × 64 → 128 ones need a separate high-half multiply. So the
64-bit code is selected on x64 only. Apple's arm64 cores were not measured. A short AEAD message
gets its Poly1305 key and keystream from one 4-block call from two blocks with SSE2, from three
with NEON, where a 4-block call costs more than two scalar blocks.

The portable SHA-256 computes the whole message schedule before the rounds and writes majority
as three ANDs: against the noise-c code librats carried, that measured +3% with GCC 14, even with
Clang 19 and +5% with MSVC, where the previous spelling was 10–13% slower with GCC and Clang.

## Tests and fuzzing

**Tests** check known answers:
- the FIPS 180 examples, including one million times `a`;
- RFC 4231 and RFC 2202 for HMAC, and RFC 5869 for HKDF;
- expected values computed independently with Python's `hashlib` (OpenSSL), covering every
  message length from 0 to 600 bytes and every HMAC key length around the block size.

They also check that the digest does not depend on how the input is split across `update()`
calls. That includes every two-point split and byte-at-a-time input, which is the regression
test for the librats SHA-1 defects.

The compression function in use (SHA-NI, ARMv8 or portable) is checked against the portable one
from 500 random states over runs of 0 to 9 random blocks, and each of them on its own against
the FIPS answer for `abc`, so the portable code is covered on machines that never select it.

The ciphers, MAC and key agreement are checked against:
- RFC 8439's examples and all of its appendix A (ChaCha20 block function and encryption,
  Poly1305 including the edge cases of the final reduction, Poly1305 key generation, AEAD
  decryption), extracted from the RFC text by a script and checked against OpenSSL before use;
- RFC 7748 §5.2 (two vectors, 1 and 1 000 iterations; the million-iteration one is a disabled
  test) and §6.1, RFC 7693's BLAKE2 examples and its self-test over keyed and unkeyed hashes of
  several lengths;
- Project Wycheproof's 518 X25519 and 316 ChaCha20-Poly1305 vectors (twists, small-order and
  non-canonical points; modified tags, edge cases of Poly1305), converted to C++ by
  `tests/crypto/vectors/wycheproof_to_inc.py` so the tests read no files and run on devices;
- the other implementation: the ChaCha20 kernel in use against the portable one from 300 random
  states and lengths (counters near 2^32 included), and the 64-bit against the 32-bit X25519 and
  Poly1305 code on random and extreme inputs, so 32-bit code is tested on 64-bit machines.

They also check that a sealed message opens to itself in place and out of place, that changing
any bit of it, of the AAD, the nonce or the key is rejected with nothing written, and that any
split of a message gives the same ChaCha20 output, Poly1305 tag and BLAKE2 digest.

**Fuzzing.** The `cipher` fuzz target compares the ChaCha20 kernel with the portable one from a
state the input chooses, splits messages for ChaCha20 and Poly1305 as the input says, compares
the two Poly1305 and the two X25519 implementations, and seals, opens and tampers with an AEAD
message whose key, nonce, AAD and position of the changed byte come from the input. The `hash`
fuzz target feeds arbitrary input in pieces whose sizes the input
chooses, and compares the result with one-shot hashing and with a reused HMAC or keyed BLAKE2 object
(BLAKE2s and BLAKE2b included, with a key length and digest size the input picks). It also
checks which output lengths HKDF accepts, and that the SHA-1 and SHA-256 kernels in use agree
with the portable ones from a state the input chooses.
