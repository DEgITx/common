#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#if DEGITX_ARCH_X86_FAMILY
#include <degitx/core/platform/cpuid_x86.hpp>
#else
#include <windows.h>
#endif

namespace degitx::detail {

const CpuFeatures& cpu_features() noexcept {
    static const CpuFeatures kFeatures = [] {
#if DEGITX_ARCH_X86_FAMILY
        return detect_x86_features();
#else
        CpuFeatures features;
        features.arm_crc32 =
            ::IsProcessorFeaturePresent(PF_ARM_V8_CRC32_INSTRUCTIONS_AVAILABLE) != FALSE;
        return features;
#endif
    }();
    return kFeatures;
}

} // namespace degitx::detail
