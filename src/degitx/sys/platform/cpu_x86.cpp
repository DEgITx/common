// x64 and 32-bit x86 feature detection (every OS): CPUID for what the CPU implements, XGETBV for
// which register state the OS saves (an AVX instruction without OS support faults).

#include <degitx/core/platform.hpp>

#if DEGITX_ARCH_X86_FAMILY

#include <degitx/sys/platform/cpu_platform.hpp>

#if DEGITX_COMPILER_MSVC_ABI
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#if DEGITX_OS_APPLE
#include <sys/sysctl.h>
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace degitx::sys::detail {
namespace {

struct Registers {
    std::uint32_t eax = 0;
    std::uint32_t ebx = 0;
    std::uint32_t ecx = 0;
    std::uint32_t edx = 0;
};

Registers cpuid(std::uint32_t leaf, std::uint32_t subleaf = 0) noexcept {
    Registers r;
#if DEGITX_COMPILER_MSVC_ABI
    std::array<int, 4> raw{};
    __cpuidex(raw.data(), static_cast<int>(leaf), static_cast<int>(subleaf));
    r.eax = static_cast<std::uint32_t>(raw[0]);
    r.ebx = static_cast<std::uint32_t>(raw[1]);
    r.ecx = static_cast<std::uint32_t>(raw[2]);
    r.edx = static_cast<std::uint32_t>(raw[3]);
#else
    __cpuid_count(leaf, subleaf, r.eax, r.ebx, r.ecx, r.edx);
#endif
    return r;
}

// XCR0: the register state the OS saves on context switches.
std::uint64_t xgetbv0() noexcept {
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

constexpr bool bit(std::uint32_t value, unsigned index) noexcept {
    return ((value >> index) & 1U) != 0;
}

std::string trimmed(std::string_view text) {
    const std::size_t first = text.find_first_not_of(' ');
    if (first == std::string_view::npos) {
        return {};
    }
    return std::string(text.substr(first, text.find_last_not_of(' ') - first + 1));
}

#if DEGITX_OS_APPLE
// macOS enables the AVX-512 state lazily, on first use, so XCR0 may not show it yet.
bool apple_flag(const char* name) noexcept {
    int value = 0;
    std::size_t size = sizeof(value);
    return ::sysctlbyname(name, &value, &size, nullptr, 0) == 0 && value != 0;
}
#endif

} // namespace

void detect_x86_features(CpuInfo& info) {
    info.arch = DEGITX_ARCH_X64 ? CpuArch::x64 : CpuArch::x86;
    const Registers leaf0 = cpuid(0);
    std::array<char, 13> vendor{};
    std::memcpy(vendor.data(), &leaf0.ebx, 4);
    std::memcpy(vendor.data() + 4, &leaf0.edx, 4);
    std::memcpy(vendor.data() + 8, &leaf0.ecx, 4);
    info.vendor = vendor.data();

    if (cpuid(0x80000000U).eax >= 0x80000004U) {
        std::array<char, 49> brand{};
        for (std::size_t i = 0; i < 3; ++i) {
            const Registers r = cpuid(0x80000002U + static_cast<std::uint32_t>(i));
            std::memcpy(brand.data() + (i * 16), &r.eax, 4);
            std::memcpy(brand.data() + (i * 16) + 4, &r.ebx, 4);
            std::memcpy(brand.data() + (i * 16) + 8, &r.ecx, 4);
            std::memcpy(brand.data() + (i * 16) + 12, &r.edx, 4);
        }
        info.brand = trimmed(brand.data());
    }

    const std::uint32_t max_leaf = leaf0.eax;
    if (max_leaf < 1) {
        return;
    }
    CpuFeatureSet& f = info.features;
    const Registers leaf1 = cpuid(1);
    f.set(CpuFeature::sse2, bit(leaf1.edx, 26));
    f.set(CpuFeature::sse3, bit(leaf1.ecx, 0));
    f.set(CpuFeature::pclmul, bit(leaf1.ecx, 1));
    f.set(CpuFeature::ssse3, bit(leaf1.ecx, 9));
    f.set(CpuFeature::sse4_1, bit(leaf1.ecx, 19));
    f.set(CpuFeature::sse4_2, bit(leaf1.ecx, 20));
    f.set(CpuFeature::popcnt, bit(leaf1.ecx, 23));
    f.set(CpuFeature::aes, bit(leaf1.ecx, 25));

    const std::uint64_t xcr0 = bit(leaf1.ecx, 27) ? xgetbv0() : 0; // OSXSAVE
    const bool os_avx = (xcr0 & 0x6U) == 0x6U;                     // XMM, YMM
#if DEGITX_OS_APPLE
    const bool os_avx512 = (xcr0 & 0xE6U) == 0xE6U || (os_avx && apple_flag("hw.optional.avx512f"));
#else
    const bool os_avx512 = (xcr0 & 0xE6U) == 0xE6U; // + opmask, ZMM
#endif
    if (os_avx) {
        f.set(CpuFeature::avx, bit(leaf1.ecx, 28));
        f.set(CpuFeature::fma, bit(leaf1.ecx, 12));
        f.set(CpuFeature::f16c, bit(leaf1.ecx, 29));
    }

    if (max_leaf < 7) {
        return;
    }
    const Registers leaf7 = cpuid(7);
    const Registers leaf7_1 = leaf7.eax >= 1 ? cpuid(7, 1) : Registers{};
    f.set(CpuFeature::bmi1, bit(leaf7.ebx, 3));
    f.set(CpuFeature::bmi2, bit(leaf7.ebx, 8));
    f.set(CpuFeature::sha, bit(leaf7.ebx, 29));
    if (os_avx) {
        f.set(CpuFeature::avx2, bit(leaf7.ebx, 5));
        f.set(CpuFeature::avx_vnni, bit(leaf7_1.eax, 4));
    }
    if (os_avx512) {
        f.set(CpuFeature::avx512f, bit(leaf7.ebx, 16));
        f.set(CpuFeature::avx512dq, bit(leaf7.ebx, 17));
        f.set(CpuFeature::avx512cd, bit(leaf7.ebx, 28));
        f.set(CpuFeature::avx512bw, bit(leaf7.ebx, 30));
        f.set(CpuFeature::avx512vl, bit(leaf7.ebx, 31));
        f.set(CpuFeature::avx512vnni, bit(leaf7.ecx, 11));
        f.set(CpuFeature::avx512fp16, bit(leaf7.edx, 23));
        f.set(CpuFeature::avx512bf16, bit(leaf7_1.eax, 5));
    }
}

} // namespace degitx::sys::detail

#endif
