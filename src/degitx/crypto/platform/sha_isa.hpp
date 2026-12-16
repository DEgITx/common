#pragma once

// Private: what lets one binary carry the SHA kernels for instruction sets the baseline build
// does not assume. The kernels are only called after run-time detection (cpu_features()).
//
//   DEGITX_HAS_X86_SHA / DEGITX_TARGET_X86_SHA   x86 and x64: SHA-NI, with SSSE3 for the byte
//                                                swap and SSE4.1 for the state layout.
//   DEGITX_HAS_ARM_SHA / DEGITX_TARGET_ARM_SHA   arm64 with Clang or GCC: the ARMv8 SHA-1 and
//                                                SHA-256 instructions. As for CRC, Windows on
//                                                arm64 with MSVC and 32-bit arm use the portable
//                                                code.

#include <degitx/core/platform.hpp>

#if DEGITX_ARCH_X86_FAMILY
#define DEGITX_HAS_X86_SHA 1
#if DEGITX_COMPILER_CLANG || DEGITX_COMPILER_GCC
#define DEGITX_TARGET_X86_SHA __attribute__((target("sha,ssse3,sse4.1")))
#else
#define DEGITX_TARGET_X86_SHA // MSVC needs no attribute for intrinsics
#endif
#include <immintrin.h>
#else
#define DEGITX_HAS_X86_SHA 0
#endif

#if DEGITX_ARCH_ARM64 && !DEGITX_COMPILER_MSVC
#define DEGITX_HAS_ARM_SHA 1
#if defined(__ARM_FEATURE_SHA2)
#define DEGITX_TARGET_ARM_SHA
#elif DEGITX_COMPILER_CLANG
#define DEGITX_TARGET_ARM_SHA __attribute__((target("sha2")))
#else
#define DEGITX_TARGET_ARM_SHA __attribute__((target("+sha2")))
#endif
#include <arm_neon.h>
#else
#define DEGITX_HAS_ARM_SHA 0
#endif
