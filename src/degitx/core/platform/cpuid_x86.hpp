#pragma once

// Private: CPUID-based feature detection, shared by the per-OS cpu_features_*.cpp on x64 and x86.

#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

#if DEGITX_COMPILER_MSVC_ABI
#include <intrin.h>
#else
#include <cpuid.h>
#endif

namespace degitx::detail {

inline std::array<std::uint32_t, 4> cpuid(std::uint32_t leaf) noexcept {
    std::array<std::uint32_t, 4> regs{};
#if DEGITX_COMPILER_MSVC_ABI
    std::array<int, 4> raw{};
    __cpuidex(raw.data(), static_cast<int>(leaf), 0);
    for (std::size_t i = 0; i < raw.size(); ++i) {
        regs[i] = static_cast<std::uint32_t>(raw[i]);
    }
#else
    __cpuid_count(leaf, 0, regs[0], regs[1], regs[2], regs[3]);
#endif
    return regs;
}

// XCR0: the register state the OS saves on context switches. Only valid when CPUID reports
// OSXSAVE.
inline std::uint64_t xgetbv0() noexcept {
#if DEGITX_COMPILER_MSVC
    return _xgetbv(0);
#else
    // Inline assembly: Clang's _xgetbv needs the function compiled for the xsave target.
    std::uint32_t eax = 0; // NOLINT(misc-const-correctness): asm outputs
    std::uint32_t edx = 0; // NOLINT(misc-const-correctness)
    __asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0)); // NOLINT(hicpp-no-assembler)
    return (static_cast<std::uint64_t>(edx) << 32U) | eax;
#endif
}

inline CpuFeatures detect_x86_features() noexcept {
    CpuFeatures features;
    const std::uint32_t max_leaf = cpuid(0)[0];
    bool os_avx = false;
    if (max_leaf >= 1) {
        const std::uint32_t ecx = cpuid(1)[2];
        features.sse42 = (ecx & (1U << 20U)) != 0;
        features.pclmul = (ecx & (1U << 1U)) != 0;
        features.ssse3 = (ecx & (1U << 9U)) != 0;
        features.sse41 = (ecx & (1U << 19U)) != 0;
        // OSXSAVE and AVX, and the OS saves the XMM and YMM registers.
        os_avx = (ecx & (1U << 27U)) != 0 && (ecx & (1U << 28U)) != 0 && (xgetbv0() & 0x6U) == 0x6U;
    }
    if (max_leaf >= 7) {
        const std::uint32_t ebx = cpuid(7)[1]; // leaf 7, sub-leaf 0
        features.sha = (ebx & (1U << 29U)) != 0;
        features.avx2 = os_avx && (ebx & (1U << 5U)) != 0;
    }
    return features;
}

} // namespace degitx::detail
