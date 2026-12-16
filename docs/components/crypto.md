# degitx::crypto

SHA-1, SHA-256 and SHA-512, HMAC, HKDF, constant-time comparison and wiping of secrets.
No dependencies; available in every build. SHA-1 and SHA-256 use the CPU's SHA instructions
where it has them.
Design decisions: [ADR 0009](../adr/0009-cryptographic-primitives.md).

| Header | Contents |
|---|---|
| `sha1.hpp` | `Sha1` (legacy protocols only) |
| `sha256.hpp` | `Sha256` |
| `sha512.hpp` | `Sha512` |
| `hmac.hpp` | `Hmac<Hash>`, the `HashFunction` concept |
| `hkdf.hpp` | `hkdf_extract`, `hkdf_expand`, `hkdf` |
| `memory.hpp` | `secure_zero`, `constant_time_equal` |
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

Whole blocks are compressed straight from the caller's buffer; only partial blocks are
buffered.

**Hardware SHA.** `Sha1` and `Sha256` pick their compression function once, at the first use,
through core's CPU feature detection (as `crc32c` does):

| CPU | Kernel |
|---|---|
| x86 and x64 with SHA-NI (plus SSSE3, SSE4.1) | SHA extensions: Intel since Goldmont, Ice Lake (mobile), Rocket Lake / Alder Lake (desktop); AMD since Zen |
| arm64 with the ARMv8 SHA-1 / SHA-256 instructions (Linux, Android, Apple) | ARMv8 crypto extensions |
| anything else (older x86, 32-bit arm, MSVC on Windows arm64) | portable |

`Sha512` is portable everywhere. The instruction-set specific functions are compiled into the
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

## Secrets in memory

- **`secure_zero(span)`** zeroes memory. Unlike a `memset` before the memory goes out of use,
  the compiler cannot remove it.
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

**Fuzzing.** The `hash` fuzz target feeds arbitrary input in pieces whose sizes the input
chooses, and compares the result with one-shot hashing and with a reused HMAC object. It also
checks which output lengths HKDF accepts, and that the SHA-1 and SHA-256 kernels in use agree
with the portable ones from a state the input chooses.
