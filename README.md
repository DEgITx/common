# libdegitx

Cross-platform C++20 library of reusable building blocks and common code, namespace `degitx`, MIT license:

- **Foundations** — error model and `Result<T>`, data structures (containers, lock-free queues,
  arenas), byte I/O, text and time utilities;
- **Algorithms and codecs** — hashing and checksums, UTF-8, hex/base64, number parsing,
  JSON/XML, bencode, compression;
- **Ready-made components** — an async runtime (event loop + coroutines), networking, TLS,
  HTTP/WebSocket, logging, metrics, a SQLite wrapper and a service host.

Each piece is written once and shared by several projects instead of being re-implemented in
each of them, so it is held to one bar:

- **Efficient** — no hidden copies or allocations on hot paths, zero-copy parsing where the
  format allows, hardware acceleration where the CPU has it (CRC32C), no CPU use when idle;
- **Proven** — unit tests including error paths, benchmarks for hot paths, fuzz targets for
  parsers of untrusted input, clean under sanitizers;
- **Predictable** — no exceptions (`Result<T>`), RAII, documented ownership and thread-safety,
  standard library only by default.

**Status:** early development — the project skeleton is in place, components arrive stage by
stage (see [`docs/PLAN.md`](docs/PLAN.md)). The API is not stable before 1.0.

| Platform | Toolchains |
|---|---|
| Windows 10+ (x64, arm64) | MSVC 19.44+ (VS 2022 17.14), clang-cl 19+ |
| Windows 10+ (x86) | MSVC 19.44+ |
| Linux (x64, arm64, i686) | GCC 14+, Clang 19+ |
| macOS 13.3+ | Apple Clang 16+ (Xcode 16) |
| Android (API 24+; arm64-v8a, armeabi-v7a, x86_64, x86) | NDK r28+ |
| iOS 16.3+ (arm64, Simulator) | Apple Clang 16+ (Xcode 16) |

## Using it

Add the repository as a git submodule and link the components you need:

```sh
git submodule add https://github.com/DEgITx/libdegitx external/libdegitx
```

```cmake
add_subdirectory(external/libdegitx)
target_link_libraries(my_app PRIVATE degitx::core)    # or degitx::common for everything
```

```cpp
#include <degitx/core/version.hpp>
```

As a subproject, libdegitx builds only its libraries (no tests, benchmarks or fuzzers) and never
changes the consumer's compiler flags. Optional components need their dependency enabled:
`DEGITX_WITH_OPENSSL` (tls), `DEGITX_WITH_ZLIB` (compress), `DEGITX_WITH_SQLITE` (sqlite).

Or install it (`cmake --install <build> --prefix <dir>`) and find the package; the target names
are the same:

```cmake
find_package(degitx 0.1 REQUIRED COMPONENTS core net)
target_link_libraries(my_app PRIVATE degitx::net)
```

A library that brings libdegitx along adds it only when nobody else did, so one binary never links
two copies:

```cmake
if(NOT TARGET degitx::core)
    add_subdirectory(external/libdegitx)
endif()
```

If that library installs targets that link libdegitx, it also sets `DEGITX_INSTALL=ON` (install
rules are off in a subproject) and calls `find_dependency(degitx 0.1)` in its package config.
See [ADR 0019](docs/adr/0019-install-and-package.md).

libdegitx is static by default. `DEGITX_SHARED=ON` (experimental, no install rules yet) builds every
component into one shared library, `degitx`, with the same target names; the public headers mark
their exports with `DEGITX_API`. See [ADR 0020](docs/adr/0020-shared-library-exports.md).

## Building and testing

Requirements: CMake 3.25+, Ninja, [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT`
set (manifest mode installs GTest and Google Benchmark).

```powershell
# Windows: enter the Visual Studio developer environment first
. tools/dev-env.ps1
cmake --workflow --preset windows-msvc-debug     # configure + build + test
# 32-bit x86, in a separate shell: . tools/dev-env.ps1 -Arch x86
cmake --workflow --preset windows-msvc-x86-debug
```

```bash
cmake --workflow --preset linux-clang-debug      # Linux
cmake --workflow --preset linux-clang-asan       # ASan + UBSan
cmake --workflow --preset macos-clang-debug      # macOS
```

```bash
# iOS (macOS with Xcode): a device build, and the tests in a Simulator
cmake --workflow --preset ios-arm64-release
cmake --workflow --preset ios-sim-arm64-debug && tools/ios-sim-test.sh
```

```powershell
# Android: build, then run the tests on a connected device
cmake --workflow --preset android-arm64-debug
tools/android-test.ps1 -Preset android-arm64-debug
```

`cmake --list-presets` shows every configuration. Release presets also build the benchmarks
(`build/<preset>/bench/<component>/degitx_bench_<component>`); `linux-clang-fuzz` builds and runs
the libFuzzer targets.

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — design, components, conventions
- [`docs/PLAN.md`](docs/PLAN.md) — development stages and their status
- [`docs/adr/`](docs/adr/) — architecture decision records
- [`CHANGELOG.md`](CHANGELOG.md) — notable and breaking changes

## License

MIT, see [`LICENSE`](LICENSE). Third-party code notices: [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
