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
        // HWCAP_* from <asm/hwcap.h> (aarch64); spelled out to avoid the kernel header.
        constexpr unsigned long kHwcapSha1 = 1UL << 5U;
        constexpr unsigned long kHwcapSha2 = 1UL << 6U;
        constexpr unsigned long kHwcapCrc32 = 1UL << 7U;
        const unsigned long hwcap = ::getauxval(AT_HWCAP);
        CpuFeatures features;
        features.arm_crc32 = (hwcap & kHwcapCrc32) != 0;
        features.arm_sha1 = (hwcap & kHwcapSha1) != 0;
        features.arm_sha2 = (hwcap & kHwcapSha2) != 0;
        return features;
#else
        // 32-bit arm: HWCAP2_* from the arm <asm/hwcap.h>, set when an ARMv8 core runs
        // AArch32 code.
        constexpr unsigned long kHwcap2Sha1 = 1UL << 2U;
        constexpr unsigned long kHwcap2Sha2 = 1UL << 3U;
        constexpr unsigned long kHwcap2Crc32 = 1UL << 4U;
        const unsigned long hwcap2 = ::getauxval(AT_HWCAP2);
        CpuFeatures features;
        features.arm_crc32 = (hwcap2 & kHwcap2Crc32) != 0;
        features.arm_sha1 = (hwcap2 & kHwcap2Sha1) != 0;
        features.arm_sha2 = (hwcap2 & kHwcap2Sha2) != 0;
        return features;
#endif
    }();
    return kFeatures;
}

} // namespace degitx::detail
