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
//
// Exactly one of X64, X86_32, ARM64, ARM32 is 1. X86_32 is i686 with SSE2 (x87-only builds get
// different floating-point results); ARM32 is ARMv7-A or newer in AArch32 mode. The FAMILY macros
// group an instruction set's 32- and 64-bit forms (CPUID, cache geometry); 64BIT is 1 on 64-bit
// targets, where pointers and std::size_t have 64 bits.

#if defined(_M_X64) || defined(__x86_64__)
#define DEGITX_ARCH_X64 1
#elif defined(_M_IX86) || defined(__i386__)
#define DEGITX_ARCH_X86_32 1
#elif defined(_M_ARM64) || defined(__aarch64__)
#define DEGITX_ARCH_ARM64 1
#elif defined(__arm__)
#define DEGITX_ARCH_ARM32 1
#else
#error "degitx: unsupported architecture (x64, x86, arm64 and armv7 only)"
#endif

#ifndef DEGITX_ARCH_X64
#define DEGITX_ARCH_X64 0
#endif
#ifndef DEGITX_ARCH_X86_32
#define DEGITX_ARCH_X86_32 0
#endif
#ifndef DEGITX_ARCH_ARM64
#define DEGITX_ARCH_ARM64 0
#endif
#ifndef DEGITX_ARCH_ARM32
#define DEGITX_ARCH_ARM32 0
#endif

#define DEGITX_ARCH_X86_FAMILY (DEGITX_ARCH_X64 || DEGITX_ARCH_X86_32)
#define DEGITX_ARCH_ARM_FAMILY (DEGITX_ARCH_ARM64 || DEGITX_ARCH_ARM32)
#define DEGITX_ARCH_64BIT (DEGITX_ARCH_X64 || DEGITX_ARCH_ARM64)

// Nested checks: each macro is only evaluated where it is guaranteed to exist (-Wundef).
#if DEGITX_ARCH_X86_32
#if defined(_MSC_VER) && defined(__clang__)
// Clang (19) cannot compile coroutines for the 32-bit MSVC ABI: an argument of a non-trivially
// copyable type passed by value (`inalloca`) inside a coroutine is miscompiled, and symmetric
// transfer fails in the backend ("failed to perform tail call elimination on a call site marked
// musttail"). cl.exe is fine; Clang on 32-bit Linux and Android is not affected.
#error "degitx: clang-cl is not supported for 32-bit x86 Windows (coroutine codegen); use MSVC"
#elif defined(_MSC_VER)
#if _M_IX86_FP < 2
#error "degitx: 32-bit x86 requires SSE2 (/arch:SSE2, the MSVC default)"
#endif
#elif !defined(__SSE2__) || !defined(__SSE2_MATH__)
#error "degitx: 32-bit x86 requires SSE2 floating point (-msse2 -mfpmath=sse)"
#endif
#endif

#if DEGITX_ARCH_ARM32
#if defined(_M_ARM)
#error "degitx: 32-bit arm Windows is not supported"
#elif __ARM_ARCH < 7
#error "degitx: 32-bit arm requires ARMv7-A or newer"
#endif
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

static_assert(sizeof(void*) == (DEGITX_ARCH_64BIT ? 8 : 4),
              "degitx: pointer size does not match the detected architecture");
static_assert(std::endian::native == std::endian::little,
              "degitx: only little-endian targets are supported");
