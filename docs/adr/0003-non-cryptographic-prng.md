# 0003. Non-cryptographic PRNG: xoshiro256++ with our own distributions

Status: Accepted
Date: 2026-12-13

## Context
Consumers need cheap randomness that does not have to be secret: DHT targets and random-slot
eviction, piece-picking order, jitter for retries and timers, port and id choices that are
also checked by the protocol, sampling, tests and benchmarks. The reference code uses
`std::mt19937` seeded from `std::random_device` with `std::uniform_int_distribution` /
`std::shuffle` (librats, 37 places) and PCG32 (dx).

Problems with the standard approach: `mt19937` carries 2.5 KiB of state (5 KiB for the 64-bit
variant) and fails linear-complexity tests, and the algorithms of `uniform_int_distribution`,
`uniform_real_distribution` and `std::shuffle` are implementation-specific. The same seed
therefore gives different results under MSVC STL, libstdc++ and libc++, which makes failures
irreproducible across platforms.

Requirements:
- a 64-bit output and small state;
- statistical quality with no known practical flaws;
- a long period, and independent streams for threads;
- deterministic results everywhere, `constexpr`, a permissive license.

Unpredictability is not a requirement here: secrets come from the OS CSPRNG
(`sys::secure_random`).

Candidates (benchmark-only implementations in `bench/core/random_bench.cpp`):

| Generator | State | Period | Streams | Notes |
|---|---|---|---|---|
| xoshiro256++ | 32 B | 2^256 − 1 | `jump` (2^128), `long_jump` (2^192) | Vigna's all-purpose recommendation; Rust `SmallRng` on 64-bit |
| xoshiro256** | 32 B | 2^256 − 1 | same | its multiplicative scrambler is invertible: multiplying outputs by 9⁻¹ (O'Neill) exposes the linear engine to tests |
| PCG64 DXSM | 16 B | 2^128 | by increment | NumPy's default; needs a 128-bit LCG step |
| PCG32 | 16 B | 2^64 | by increment | 32-bit output, two calls per 64-bit value (dx) |
| wyrand | 8 B | 2^64 | none | the fastest; short period, no jump, and streams from different seeds overlap with birthday probability |
| SplitMix64 | 8 B | 2^64 | none | fine for seeding, too short as a general generator |
| `std::mt19937_64` | 2.5 KiB | 2^19937 − 1 | none | linear-complexity failures; distributions not portable |

Measured on Windows x64 (release, median). The first two columns are ns per 64-bit value
(latency of a call); the last two are values per ns in a summing loop (throughput).

| Generator | MSVC ns | clang-cl ns | MSVC per ns | clang-cl per ns |
|---|---|---|---|---|
| xoshiro256++ | 0.57 | 0.82 | 1.73 | 1.30 |
| xoshiro256** | 0.57 | 0.85 | 1.70 | 1.24 |
| SplitMix64 | 0.57 | 0.59 | 2.06 | 0.99 |
| wyrand | 0.56 | 0.38 | 2.61 | 1.15 |
| PCG64 DXSM | 1.15 | 1.77 | 0.88 | 0.53 |
| PCG32 (64-bit value) | 1.58 | 2.46 | 0.63 | 0.42 |
| `std::mt19937_64` | 1.41 | 1.88 | 0.72 | 0.69 |

## Decision
- **The generator is `Xoshiro256PlusPlus` (xoshiro256++ 1.0).**
  - It is bit-identical to the reference code (vectors of Rust's `rand_xoshiro` for state
    {1, 2, 3, 4}).
  - The jump constants were verified against T^(2^128) and T^(2^192), computed as GF(2)
    matrices.
  - It is as fast as xoshiro256** and 2–3x faster than PCG and `mt19937_64`.
  - It has 2^256 − 1 period, jumps for streams, and no known scrambler weakness.
  - wyrand is faster, but it was rejected for its 2^64 period and missing jump.
- **Seeding.** A 64-bit seed is expanded with SplitMix64, as the authors recommend: every seed,
  including 0, gives a well-mixed state. A saved `state()` can be restored; the all-zero state
  is a checked precondition. `SplitMix64` is public, for deriving seeds.
- **Our own distributions.**
  - `uniform_below` / `uniform_int` use Lemire's multiply-shift with rejection: unbiased, and a
    division only when a rejection is possible.
  - `uniform_double` is 53 bits × 2⁻⁵³, in [0, 1).
  - `bernoulli` compares `uniform_double` with p.
  - `shuffle` is Fisher–Yates from the back.
  - `fill_random` writes little-endian words.

  They accept any `RandomGenerator64` (also `std::mt19937_64`). Results are identical on every
  platform, and the sequences are API: a change is breaking and noted in CHANGELOG.
- The generators satisfy `std::uniform_random_bit_generator`, so the standard algorithms
  still work where portability does not matter.
- `random.hpp` does not include `<random>`.
- The 64×64→128 multiply moved from the rapidhash port to `detail/int128.hpp`, shared by
  both. Hash speed is unchanged (4 bytes: 2.2 ns; 4096 bytes: 87 ns, MSVC).

Distributions, ns per call (MSVC / clang-cl):

| Distribution | Ours | `std::` + mt19937_64 |
|---|---|---|
| `uniform_below(6)` | 0.84 / 0.91 | 1.90 / 2.02 |
| `uniform_double` | 1.20 / 0.86 | 2.65 / 2.02 |
| `shuffle`, 1024 ints | 1.0 µs / 0.96 µs | 8.6 µs / 5.4 µs |
| `fill_random`, 4096 B | 9.1 / 9.9 GiB/s | — |
| `jump()` | 510 / 176 ns | — |

## Consequences
- One small, fast, reproducible generator for all components. Tests that use a seeded
  generator produce the same values on every CI platform.
- Not for secrets: the generator state is recoverable from a few outputs. Ids an attacker must not
  predict (e.g. DHT transaction ids used against spoofing) take `sys::secure_random`, either
  directly or as the seed of a per-connection generator; header docs say so.
- No process-wide generator in core (no mutable global state). Unpredictable seeding needs
  OS entropy and arrives with `sys::secure_random`; until then, consumers seed explicitly.
