// Linux and Android.
#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#if DEGITX_ARCH_X64
#include <degitx/core/platform/cpuid_x64.hpp>
#else
#include <sys/auxv.h>
#endif

namespace degitx::detail {

const CpuFeatures& cpu_features() noexcept {
    static const CpuFeatures kFeatures = [] {
#if DEGITX_ARCH_X64
        return detect_x64_features();
#else
        // HWCAP_CRC32 from <asm/hwcap.h> (aarch64); spelled out to avoid the kernel header.
        constexpr unsigned long kHwcapCrc32 = 1UL << 7U;
        CpuFeatures features;
        features.arm_crc32 = (::getauxval(AT_HWCAP) & kHwcapCrc32) != 0;
        return features;
#endif
    }();
    return kFeatures;
}

} // namespace degitx::detail
