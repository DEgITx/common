# 0002. Non-cryptographic hash: rapidhash V3

Status: Accepted
Date: 2026-12-12

## Context
Hash tables (string-keyed maps everywhere: HTTP headers, JSON objects, caches), deduplication
keys and checksums of in-memory data need a fast 64-bit hash with good distribution. The
reference code uses FNV-1a (dx) and `std::hash` (librats). Both process one byte at a time;
`std::hash` is FNV-1a on MSVC and libc++ uses a CityHash/Murmur variant; on integers most
standard libraries use the identity, which clusters consecutive keys in open-addressing tables.
Requirements: excellent speed for short keys (4–64 bytes dominate lookups), high throughput
for large inputs, SMHasher-clean quality, permissive license, portable C++20 without SIMD
dispatch, identical results on every platform, usable in constant expressions.

Candidates considered: FNV-1a (simple, slow, weak), wyhash final4 (fast, public domain),
rapidhash V3 (wyhash successor, MIT, passes SMHasher3, faster than wyhash on short inputs),
XXH3 (excellent, but large and its best speed needs SIMD dispatch), komihash (MIT, slower on
short keys).

## Decision
- `hash_bytes` is a port of rapidhash V3 (`RAPIDHASH_COMPACT`, `RAPIDHASH_FAST`), bit-identical
  to upstream (verified on 24k random inputs with both 128-bit multiply paths). The short path
  (≤ 16 bytes) is force-inlined; longer inputs go to an out-of-line function, which made short
  keys 4x faster under MSVC than a monolithic inline function.
- Integers use the splitmix64 finalizer (`hash_mix`), which is bijective: distinct 64-bit keys
  never collide. `hash_combine` uses one rapidhash 128-bit multiply-mix.
- `Hash<T>` / `TransparentHash` make `std::unordered_*` use these, with heterogeneous lookup for
  string keys.
- Hash values are not a persistence format; a version may change them (noted in CHANGELOG).

Measured (Windows x64, release, median; ns per call):

| Bytes | rapidhash MSVC | rapidhash clang-cl | std::hash MSVC | FNV-1a MSVC |
|---|---|---|---|---|
| 4 | 2.2 | 1.0 | 2.9 | 2.9 |
| 16 | 2.2 | 1.1 | 8.2 | 8.1 |
| 64 | 4.1 | 2.9 | 54 | 29 |
| 256 | 8.6 | 7.4 | 268 | 166 |
| 4096 | 87 (43 GiB/s) | 81 (48 GiB/s) | 4446 (0.9 GiB/s) | 2994 |

## Consequences
- One hash for all components; consumers needing persistence-stable hashes must use a
  specified algorithm (CRC32C, SHA-256) instead.
- No HashDoS resistance by default; tables exposed to adversarial keys can pass a secret seed.
- The PRNG choice (planned in the same ADR) is deferred to its own ADR when `random.hpp` lands.
