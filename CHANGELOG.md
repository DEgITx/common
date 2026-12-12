# Changelog

All notable changes, especially breaking API changes with migration notes for consumers.
Versions are `0.x` until the API settles; consumers pin commits.

## Unreleased

- Project skeleton: CMake components, presets for Windows/Linux/macOS/Android, vcpkg manifest,
  CI, GTest/Google Benchmark/libFuzzer wiring, `degitx::core` with platform detection and version.
- `degitx::core`: `compiler.hpp` macros, assertions (`DEGITX_ASSERT*`, `DEGITX_CHECK*`,
  `DEGITX_UNREACHABLE`, `set_assert_handler`), `ScopeExit`, `Error`/`Errc`/`ErrorDomain`,
  `Result<T>`/`Status` and the `DEGITX_TRY*` / `DEGITX_CO_TRY*` macros (ADR 0001).
