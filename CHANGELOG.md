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
