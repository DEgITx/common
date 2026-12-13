# degitx::crypto

SHA-1, SHA-256 and SHA-512, HMAC, HKDF, constant-time comparison and wiping of secrets.
Portable, with no dependencies; available in every build.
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
buffered. Hardware SHA (SHA-NI, ARMv8) will be added behind the same API, chosen at run time.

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

MSVC x64 release, 3.9 GHz; measured with `degitx_bench_crypto`.

| Operation | degitx | Windows CNG (uses SHA-NI) |
|---|---|---|
| SHA-1, 64 KiB | 574 MiB/s | 896 MiB/s |
| SHA-256, 64 KiB | 313 MiB/s | 3.7 GiB/s |
| SHA-512, 64 KiB | 477 MiB/s | 635 MiB/s |
| SHA-256, 64 B message | 412 ns | 128 ns |
| HMAC-SHA256, 64 B, new key | 1.16 µs | |
| HMAC-SHA256, 64 B, reused key | 0.66 µs | |
| HKDF-SHA256, one 32-byte key | 1.8 µs | |
| `constant_time_equal`, 32 B | 7.6 ns | |

## Tests and fuzzing

**Tests** check known answers:
- the FIPS 180 examples, including one million times `a`;
- RFC 4231 and RFC 2202 for HMAC, and RFC 5869 for HKDF;
- expected values computed independently with Python's `hashlib` (OpenSSL), covering every
  message length from 0 to 600 bytes and every HMAC key length around the block size.

They also check that the digest does not depend on how the input is split across `update()`
calls. That includes every two-point split and byte-at-a-time input, which is the regression
test for the librats SHA-1 defects.

**Fuzzing.** The `hash` fuzz target feeds arbitrary input in pieces whose sizes the input
chooses, and compares the result with one-shot hashing and with a reused HMAC object. It also
checks which output lengths HKDF accepts.
