# Changelog

All notable changes, especially breaking API changes with migration notes for consumers.
Versions are `0.x` until the API settles; consumers pin commits.

## Unreleased

- Project skeleton: CMake components, presets for Windows/Linux/macOS/Android, vcpkg manifest,
  CI, GTest/Google Benchmark/libFuzzer wiring, `degitx::core` with platform detection and version.
- `degitx::core`: `compiler.hpp` macros, assertions (`DEGITX_ASSERT*`, `DEGITX_CHECK*`,
  `DEGITX_UNREACHABLE`, `set_assert_handler`), `ScopeExit`, `Error`/`Errc`/`ErrorDomain`,
  `Result<T>`/`Status` and the `DEGITX_TRY*` / `DEGITX_CO_TRY*` macros (ADR 0001).
- `degitx::core`: `endian.hpp` (`byteswap`, `load_le/be`, `store_le/be`), `byte_io.hpp`
  (`ByteReader`, `ByteWriter`, `append_le/be/bytes`), `hash.hpp` (`hash_bytes` = rapidhash V3,
  `hash_mix`, `hash_combine`, `Hash<T>`, `TransparentHash`; ADR 0002), `crc.hpp` (`crc32`,
  `crc32c` with SSE4.2 / ARMv8 CRC acceleration).
- `degitx::core` containers: `SmallVector<T, N>`, `FunctionRef<R(Args...)>`,
  `InplaceFunction<R(Args...), Capacity>`, `RingBuffer<T>`, `MpmcQueue<T>`, `SpscQueue<T>`;
  `cpu_relax.hpp` (`cpu_relax`, `kCacheLineSize`, `kDestructiveInterferenceSize`);
  `DEGITX_LIFETIMEBOUND` in `compiler.hpp`.
- `degitx::core` memory: `memory.hpp` (`align_up`, `is_aligned`, `AlignedBuffer`), `arena.hpp`
  (`MonotonicArena` — a `std::pmr::memory_resource` with markers — and `ArenaScope`);
  `DEGITX_ASAN_ENABLED` in `compiler.hpp`.
- Fix: `std::formatter<Error>` / `std::formatter<Errc>` now accept any format context, so
  `std::format("{}", error)` compiles with the libc++ of NDK r28.
