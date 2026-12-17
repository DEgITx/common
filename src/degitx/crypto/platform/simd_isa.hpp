#pragma once

// Private: the vector instruction sets the ChaCha20 kernels use.
//
//   DEGITX_HAS_SSE2                            x64, and x86 built for SSE2 (the compiler's
//                                              baseline there, so no run-time check).
//   DEGITX_HAS_AVX2 / DEGITX_TARGET_AVX2       x86 and x64: AVX2, which the baseline build does
//                                              not assume; called only after run-time detection
//                                              (cpu_features().avx2).
//   DEGITX_HAS_NEON                            arm64, and 32-bit arm built for NEON (Android's
//                                              armeabi-v7a is), with Clang or GCC. As for SHA,
//                                              Windows on arm64 with MSVC uses the portable code.

#include <degitx/core/platform.hpp>

#if DEGITX_ARCH_X86_FAMILY &&                                                                      \
    (DEGITX_ARCH_X64 || defined(__SSE2__) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define DEGITX_HAS_SSE2 1
#include <emmintrin.h>
#else
#define DEGITX_HAS_SSE2 0
#endif

#if DEGITX_HAS_SSE2
#define DEGITX_HAS_AVX2 1
#if DEGITX_COMPILER_CLANG || DEGITX_COMPILER_GCC
#define DEGITX_TARGET_AVX2 __attribute__((target("avx2")))
#else
#define DEGITX_TARGET_AVX2 // MSVC needs no attribute for intrinsics
#endif
#include <immintrin.h>
#else
#define DEGITX_HAS_AVX2 0
#endif

#if defined(__ARM_NEON) && !DEGITX_COMPILER_MSVC
#define DEGITX_HAS_NEON 1
#include <arm_neon.h>
#else
#define DEGITX_HAS_NEON 0
#endif
