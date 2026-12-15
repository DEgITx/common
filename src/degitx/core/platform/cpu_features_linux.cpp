// Linux and Android.
#include <degitx/core/platform.hpp>
#include <degitx/core/platform/cpu_features.hpp>

#if DEGITX_ARCH_X86_FAMILY
#include <degitx/core/platform/cpuid_x86.hpp>
#else
#include <sys/auxv.h>
#endif

namespace degitx::detail {

const CpuFeatures& cpu_features() noexcept {
    static const CpuFeatures kFeatures = [] {
#if DEGITX_ARCH_X86_FAMILY
        return detect_x86_features();
#elif DEGITX_ARCH_ARM64
        // HWCAP_CRC32 from <asm/hwcap.h> (aarch64); spelled out to avoid the kernel header.
        constexpr unsigned long kHwcapCrc32 = 1UL << 7U;
        CpuFeatures features;
        features.arm_crc32 = (::getauxval(AT_HWCAP) & kHwcapCrc32) != 0;
        return features;
#else
        // 32-bit arm: HWCAP2_CRC32 from the arm <asm/hwcap.h>, set when an ARMv8 core runs
        // AArch32 code.
        constexpr unsigned long kHwcap2Crc32 = 1UL << 4U;
        CpuFeatures features;
        features.arm_crc32 = (::getauxval(AT_HWCAP2) & kHwcap2Crc32) != 0;
        return features;
#endif
    }();
    return kFeatures;
}

} // namespace degitx::detail
