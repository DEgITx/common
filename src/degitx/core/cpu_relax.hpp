#pragma once

// Spin-wait hint and cache geometry constants for lock-free code.
//
//   cpu_relax()                    call in every iteration of a spin loop
//   kCacheLineSize                 size of one cache line on the target
//   kDestructiveInterferenceSize   minimum distance between two variables written by different
//                                  threads, so they never share a line (no false sharing)
//
// std::hardware_destructive_interference_size is not used: libc++ provides it only from
// LLVM 19 and GCC warns (-Winterference-size) whenever it appears in a header, because its value
// depends on -mtune and so may differ between translation units.

#include <degitx/core/platform.hpp>

#include <cstddef>

#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X86_FAMILY
#include <emmintrin.h>
#elif DEGITX_COMPILER_MSVC && DEGITX_ARCH_ARM64
#include <intrin.h>
#endif

namespace degitx {

// Apple Silicon has 128-byte lines; other supported x86 and arm cores have 64-byte lines.
#if DEGITX_OS_APPLE && DEGITX_ARCH_ARM64
inline constexpr std::size_t kCacheLineSize = 128;
#else
inline constexpr std::size_t kCacheLineSize = 64;
#endif

// x64 cores prefetch cache lines in adjacent pairs, so two hot variables 64 bytes apart still
// interfere there; 128 bytes is safe on every supported target.
inline constexpr std::size_t kDestructiveInterferenceSize = 128;

// Tells the CPU that the thread is spin-waiting: frees pipeline resources for the sibling
// hyper-thread, saves power and avoids the memory-order mis-speculation penalty when the
// awaited value changes. On arm64 `isb` is used instead of `yield`, which is a no-op on most
// cores; `isb` stalls for a short time similar to x64 `pause`. 32-bit arm uses `yield`, the hint
// ARMv7 cores (and the Linux kernel) use for spinning.
inline void cpu_relax() noexcept {
#if DEGITX_COMPILER_MSVC && DEGITX_ARCH_X86_FAMILY
    _mm_pause();
#elif DEGITX_COMPILER_MSVC && DEGITX_ARCH_ARM64
    __isb(_ARM64_BARRIER_SY);
#elif DEGITX_ARCH_X86_FAMILY
    __builtin_ia32_pause();
#elif DEGITX_ARCH_ARM64
    __asm__ __volatile__("isb sy" ::: "memory");
#else
    __asm__ __volatile__("yield" ::: "memory");
#endif
}

} // namespace degitx
