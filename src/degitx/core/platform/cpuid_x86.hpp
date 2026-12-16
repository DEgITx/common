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

inline CpuFeatures detect_x86_features() noexcept {
    CpuFeatures features;
    const std::uint32_t max_leaf = cpuid(0)[0];
    if (max_leaf >= 1) {
        const std::uint32_t ecx = cpuid(1)[2];
        features.sse42 = (ecx & (1U << 20U)) != 0;
        features.pclmul = (ecx & (1U << 1U)) != 0;
        features.ssse3 = (ecx & (1U << 9U)) != 0;
        features.sse41 = (ecx & (1U << 19U)) != 0;
    }
    if (max_leaf >= 7) {
        const std::uint32_t ebx = cpuid(7)[1]; // leaf 7, sub-leaf 0
        features.sha = (ebx & (1U << 29U)) != 0;
    }
    return features;
}

} // namespace degitx::detail
