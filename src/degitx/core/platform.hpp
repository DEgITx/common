#pragma once

// Target platform, architecture and compiler detection.
//
// Every DEGITX_OS_*, DEGITX_ARCH_* and DEGITX_COMPILER_* macro is always defined, as 0 or 1, so
// code tests them with `#if` (not `#ifdef`) and a misspelled name is caught by -Wundef.
// Platform checks belong in platform/ sources; public headers should rarely need them.

#include <bit>

// --- Operating system ------------------------------------------------------------------------
//
// Exactly one of WINDOWS, LINUX, ANDROID, MACOS, IOS is 1. LINUX means desktop/server Linux;
// Android shares the kernel APIs but is a separate target. APPLE = MACOS || IOS.
// POSIX = everything that is not Windows.

#if defined(_WIN32)
#define DEGITX_OS_WINDOWS 1
#elif defined(__ANDROID__)
#define DEGITX_OS_ANDROID 1
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#define DEGITX_OS_IOS 1
#else
#define DEGITX_OS_MACOS 1
#endif
#elif defined(__linux__)
#define DEGITX_OS_LINUX 1
#else
#error "degitx: unsupported operating system"
#endif

#ifndef DEGITX_OS_WINDOWS
#define DEGITX_OS_WINDOWS 0
#endif
#ifndef DEGITX_OS_LINUX
#define DEGITX_OS_LINUX 0
#endif
#ifndef DEGITX_OS_ANDROID
#define DEGITX_OS_ANDROID 0
#endif
#ifndef DEGITX_OS_MACOS
#define DEGITX_OS_MACOS 0
#endif
#ifndef DEGITX_OS_IOS
#define DEGITX_OS_IOS 0
#endif

#define DEGITX_OS_APPLE (DEGITX_OS_MACOS || DEGITX_OS_IOS)
#define DEGITX_OS_POSIX (!DEGITX_OS_WINDOWS)

// --- Architecture ----------------------------------------------------------------------------

#if defined(_M_X64) || defined(__x86_64__)
#define DEGITX_ARCH_X64 1
#define DEGITX_ARCH_ARM64 0
#elif defined(_M_ARM64) || defined(__aarch64__)
#define DEGITX_ARCH_X64 0
#define DEGITX_ARCH_ARM64 1
#else
#error "degitx: unsupported architecture (x64 and arm64 only)"
#endif

// --- Compiler --------------------------------------------------------------------------------
//
// CLANG covers every Clang flavour (upstream, Apple, clang-cl); CLANG_CL is the MSVC-compatible
// driver; MSVC is cl.exe only. MSVC_ABI is 1 for both cl.exe and clang-cl.

#if defined(__clang__)
#define DEGITX_COMPILER_CLANG 1
#define DEGITX_COMPILER_GCC 0
#define DEGITX_COMPILER_MSVC 0
#elif defined(__GNUC__)
#define DEGITX_COMPILER_CLANG 0
#define DEGITX_COMPILER_GCC 1
#define DEGITX_COMPILER_MSVC 0
#elif defined(_MSC_VER)
#define DEGITX_COMPILER_CLANG 0
#define DEGITX_COMPILER_GCC 0
#define DEGITX_COMPILER_MSVC 1
#else
#error "degitx: unsupported compiler"
#endif

#if defined(_MSC_VER)
#define DEGITX_COMPILER_MSVC_ABI 1
#else
#define DEGITX_COMPILER_MSVC_ABI 0
#endif

#define DEGITX_COMPILER_CLANG_CL (DEGITX_COMPILER_CLANG && DEGITX_COMPILER_MSVC_ABI)

// --- Language level and toolchain minimums (keep in sync with cmake/DegitxCompiler.cmake) ----

#if defined(_MSVC_LANG)
#define DEGITX_CPLUSPLUS _MSVC_LANG
#else
#define DEGITX_CPLUSPLUS __cplusplus
#endif

#if DEGITX_CPLUSPLUS < 202002L
#error "degitx: C++20 is required"
#endif

// Nested checks: each macro is only evaluated where it is guaranteed to exist (-Wundef).
#if defined(__clang__)
#if defined(__apple_build_version__)
#if __clang_major__ < 16
#error "degitx: Apple Clang 16 (Xcode 16) or newer is required"
#endif
#elif __clang_major__ < 19
#error "degitx: Clang 19 or newer is required"
#endif
#elif defined(__GNUC__)
#if __GNUC__ < 14
#error "degitx: GCC 14 or newer is required"
#endif
#elif defined(_MSC_VER)
#if _MSC_VER < 1944
#error "degitx: MSVC 19.44 (VS 2022 17.14) or newer is required"
#endif
#endif

static_assert(sizeof(void*) == 8, "degitx: only 64-bit targets are supported");
static_assert(std::endian::native == std::endian::little,
              "degitx: only little-endian targets are supported");
