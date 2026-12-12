// macOS and iOS.
#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#if DEGITX_ARCH_X64
#include <degitx/core/platform/cpuid_x64.hpp>
#endif

namespace degitx::detail {

const CpuFeatures& cpu_features() noexcept {
    static const CpuFeatures kFeatures = [] {
#if DEGITX_ARCH_X64
        return detect_x64_features();
#else
        // Every Apple arm64 core implements ARMv8.1+ including CRC32.
        CpuFeatures features;
        features.arm_crc32 = true;
        return features;
#endif
    }();
    return kFeatures;
}

} // namespace degitx::detail
