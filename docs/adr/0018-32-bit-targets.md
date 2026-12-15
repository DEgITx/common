# 0018. 32-bit targets: x86 and ARMv7 beside the 64-bit ones, MSVC only on 32-bit Windows

Status: Accepted
Date: 2026-12-15

## Context
Until now common supported only 64-bit targets and stopped the configure step on anything else.
Consumers ship where 32-bit is still common:
- **Android.** Apps ship `armeabi-v7a` next to `arm64-v8a` (cheap devices, 32-bit-only system
  images). React Native, which librats' module targets, builds `armeabi-v7a` and `x86` by default.
- **Windows.** x86 executables (installers, plug-ins hosted by 32-bit processes).

The code was written for 64-bit, with a few explicit assumptions:
- the 64 x 64 -> 128-bit multiply of rapidhash and `uniform_below` used `unsigned __int128` or the
  x64/arm64 MSVC intrinsics;
- CPU detection and CRC dispatch knew only x64 and arm64;
- `Error` was asserted to be 16 bytes.

Elsewhere 32-bit targets differ in ways the compilers mostly catch with our warnings
(`-Wconversion`, `/W4`):
- `std::size_t` is 32-bit, while file sizes, HTTP lengths, WebSocket payload lengths and hashes are
  `std::uint64_t`;
- `socklen_t` is a signed `int` on 32-bit Android;
- `std::max_align_t` is 16 bytes on 32-bit x86 Linux but 8 on 32-bit Windows and arm;
- `off_t` and (on glibc) `time_t` are 32-bit unless asked otherwise.

## Decision
1. **Targets.**
   - Windows x86 with MSVC.
   - Linux i686 with GCC or Clang.
   - Android `armeabi-v7a` (and Android `x86` from the same code, without its own preset).

   The minimums are x86 with SSE2 floating point and ARMv7-A in AArch32 mode. Each is checked in
   `<degitx/core/platform.hpp>`:
   - x87 math rounds intermediates differently, so it is rejected;
   - GCC's i686 default is x87, so the libraries add `-msse2 -mfpmath=sse` to their interface;
   - MSVC, clang-cl and the NDK already use SSE2.

   Not supported, each stopped with a message:
   - 32-bit arm Windows (gone from Windows 11);
   - big-endian targets (as before);
   - **clang-cl for 32-bit x86.**

   Clang 19 miscompiles coroutines for the 32-bit MSVC ABI, and a minimal program reproduces both
   failures:
   - an argument of a non-trivially copyable type passed by value (`inalloca`, e.g. a `Result<T>`
     to `promise.return_value`) arrives as garbage at `/O2` and crashes at `/Od`;
   - symmetric transfer stops the backend ("failed to perform tail call elimination on a call
     site marked musttail").

   cl.exe compiles the same code correctly. Clang on 32-bit Linux and Android uses neither
   mechanism and works.

2. **Platform macros.** Exactly one of `DEGITX_ARCH_X64`, `DEGITX_ARCH_X86_32`,
   `DEGITX_ARCH_ARM64`, `DEGITX_ARCH_ARM32` is 1. Three groups are defined from them:
   - `DEGITX_ARCH_X86_FAMILY`: CPUID, `pause`, SSE4.2;
   - `DEGITX_ARCH_ARM_FAMILY`: auxv capabilities, `/proc/cpuinfo`;
   - `DEGITX_ARCH_64BIT`.

   `sys::CpuArch` gains `x86` and `arm`.

3. **Sizes follow the data, not the pointer.**
   - Quantities that come from outside the process stay `std::uint64_t` everywhere: file sizes,
     offsets, content lengths, frame lengths, counters.
   - They become a `std::size_t` only after a range check against what this process can hold
     (`std::in_range`, or `std::min` with a `size_t` limit).
   - A file larger than the address space is `Errc::limit_exceeded` from `MappedFile::open`, not a
     truncated mapping.
   - Hashes stay 64-bit and are truncated to `std::size_t` only for `std::hash`-style functors and
     bucket indexes.

4. **Sizes that scale with the pointer.**
   - `Error` is 8 bytes plus a pointer (12 on 32-bit).
   - `InplaceFunction`'s default capacity is six pointers, so the object is eight pointers: one
     cache line on 64-bit, half of one on 32-bit.
   - Its storage now comes first, so the two function pointers fill the tail where
     `std::max_align_t` is 16 bytes. Before this, padding grew a default `InplaceFunction` to 48
     bytes on i686.
   - Tests assert these relations, not fixed numbers.

5. **Large files and time on 32-bit Linux and Android.** Our own translation units are compiled
   with:
   - `_FILE_OFFSET_BITS=64`, which bionic honours from API 24;
   - on glibc, `_TIME_BITS=64`.

   Public headers include no OS headers, so this never changes the library's ABI or the
   consumer's. Bionic keeps a 32-bit `time_t` on 32-bit targets: `utc_now()` there inherits the
   year-2038 limit of the platform.

6. **Fast paths on 32-bit.**
   - The wide multiply falls back to four 32 x 32 -> 64 multiplies. On MSVC x86 each is an
     explicit `__emulu`: a plain `std::uint64_t` product calls the `_allmul` helper, which made
     rapidhash of 4 KiB 2.3 times slower (1500 ns instead of 656 ns).
   - CRC32C on x86 uses the 32-bit `crc32` instruction (4 bytes per step instead of 8).
   - ARMv7 uses the slicing-by-8 tables. ARMv8 cores running AArch32 code do have CRC
     instructions and `HWCAP2_CRC32` is detected, but no AArch32 kernel is written yet.
   - 64-bit atomics stay lock-free (`cmpxchg8b`, `ldrexd`/`strexd`).

7. **Verification.**
   - CI builds and tests `windows-msvc-x86-debug`, `windows-msvc-x86-release` (benchmarks),
     `linux-gcc-x86-debug` and `linux-gcc-x86-asan` (ASan + UBSan; TSan has no 32-bit runtime).
   - CI builds `android-arm-release`; `android-arm-debug` runs on a device through
     `tools/android-test.ps1`.
   - x86 presets set `DEGITX_EXPECTED_POINTER_SIZE`, so configuring them in a 64-bit toolchain
     environment fails instead of silently building x64. On Windows:
     `. tools/dev-env.ps1 -Arch x86`.

## Consequences
- The same code and tests run on both word sizes. A new `std::uint64_t` -> `std::size_t`
  conversion is a warning (an error in our builds) on 32-bit targets, and CI catches it on the
  next push.
- Hashing, random numbers and SHA-512 are slower on 32-bit targets: the wide multiplies and the
  64-bit arithmetic cost more there. Measured for reference, not tuned. Medians on one pinned core
  of the development machine, MSVC x64 vs MSVC x86 release:

  | Benchmark | x64 | x86 |
  |---|---|---|
  | rapidhash, 16 B | 2.1 ns | ~20 ns |
  | rapidhash, 256 B | 8.6 ns | 59 ns |
  | rapidhash, 4 KiB | 87 ns | 656 ns |
  | crc32c, 4 KiB | 337 ns | 670 ns |
  | crc32 (tables), 4 KiB | 1350 ns | 1475 ns |
  | xoshiro256++ | 1.1 ns | 3.8 ns |
  | `uniform_below` | 1.3 ns | 7.3 ns |
- clang-cl x86 stays unsupported until a Clang release compiles the reproduction correctly. To
  re-check, build the core and async tests with `--target=i686-pc-windows-msvc`.
- Android `x86` and Linux armhf have no preset: the code paths are those of Android `x86` = Linux
  i686 + Android, and Linux armhf = Android `armeabi-v7a` + glibc. Add presets when a consumer
  ships them.
- An AArch32 CRC kernel (ARMv8 cores in 32-bit mode) is follow-up work if a consumer hashes large
  data on such devices.
