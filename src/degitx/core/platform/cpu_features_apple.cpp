// macOS and iOS.
#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#if DEGITX_ARCH_X86_FAMILY
#include <degitx/core/platform/cpuid_x86.hpp>
#endif

namespace degitx::detail {

const CpuFeatures& cpu_features() noexcept {
    static const CpuFeatures kFeatures = [] {
#if DEGITX_ARCH_X86_FAMILY
        return detect_x86_features();
#else
        // Every Apple arm64 core implements ARMv8.1+ including CRC32, SHA-1 and SHA-256.
        CpuFeatures features;
        features.arm_crc32 = true;
        features.arm_sha1 = true;
        features.arm_sha2 = true;
        return features;
#endif
    }();
    return kFeatures;
}

} // namespace degitx::detail
