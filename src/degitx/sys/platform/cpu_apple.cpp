// macOS and iOS: sysctl.

#include <degitx/core/platform.hpp>
#include <degitx/sys/cpu.hpp>
#include <degitx/sys/platform/cpu_platform.hpp>
#include <degitx/sys/thread.hpp>

#include <sys/sysctl.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>

namespace degitx::sys {
namespace {

std::string sysctl_string(const char* name) {
    std::size_t size = 0;
    if (::sysctlbyname(name, nullptr, &size, nullptr, 0) != 0 || size == 0) {
        return {};
    }
    std::string value(size, '\0');
    if (::sysctlbyname(name, value.data(), &size, nullptr, 0) != 0) {
        return {};
    }
    value.resize(std::string_view(value.c_str()).size());
    return value;
}

// An integer sysctl of 4 or 8 bytes; 0 if it does not exist.
std::uint64_t sysctl_uint(const char* name) {
    std::uint64_t value = 0;
    std::size_t size = sizeof(value);
    if (::sysctlbyname(name, &value, &size, nullptr, 0) != 0) {
        return 0;
    }
    if (size == sizeof(std::uint32_t)) {
        std::uint32_t value32 = 0;
        size = sizeof(value32);
        return ::sysctlbyname(name, &value32, &size, nullptr, 0) == 0 ? value32 : 0;
    }
    return value;
}

} // namespace

void detail::detect_cpu_features(CpuInfo& info) {
#if DEGITX_ARCH_X86_FAMILY
    detect_x86_features(info);
#else
    info.arch = CpuArch::arm64;
    info.vendor = "Apple";
    info.brand = sysctl_string("machdep.cpu.brand_string");
    const auto flag = [](const char* name) {
        return sysctl_uint(name) != 0;
    };
    CpuFeatureSet& f = info.features;
    f.set(CpuFeature::neon, flag("hw.optional.neon"));
    f.set(CpuFeature::crc32, flag("hw.optional.armv8_crc32"));
    f.set(CpuFeature::aes, flag("hw.optional.arm.FEAT_AES"));
    f.set(CpuFeature::pmull, flag("hw.optional.arm.FEAT_PMULL"));
    f.set(CpuFeature::sha1, flag("hw.optional.arm.FEAT_SHA1"));
    f.set(CpuFeature::sha2, flag("hw.optional.arm.FEAT_SHA256"));
    f.set(CpuFeature::sha3, flag("hw.optional.arm.FEAT_SHA3"));
    f.set(CpuFeature::atomics, flag("hw.optional.arm.FEAT_LSE"));
    f.set(CpuFeature::fp16, flag("hw.optional.arm.FEAT_FP16"));
    f.set(CpuFeature::dotprod, flag("hw.optional.arm.FEAT_DotProd"));
    f.set(CpuFeature::i8mm, flag("hw.optional.arm.FEAT_I8MM"));
    f.set(CpuFeature::bf16, flag("hw.optional.arm.FEAT_BF16"));
#endif
}

void detail::detect_cpu_topology(CpuInfo& info) {
    info.logical_cpus = static_cast<int>(sysctl_uint("hw.logicalcpu"));
    info.physical_cores = static_cast<int>(sysctl_uint("hw.physicalcpu"));
    // Apple silicon: performance level 0 is the fastest.
    if (sysctl_uint("hw.nperflevels") >= 2) {
        info.performance_cores = static_cast<int>(sysctl_uint("hw.perflevel0.physicalcpu"));
        info.efficiency_cores = info.physical_cores - info.performance_cores;
        info.caches.l1d = sysctl_uint("hw.perflevel0.l1dcachesize");
        info.caches.l2 = sysctl_uint("hw.perflevel0.l2cachesize");
    } else {
        info.caches.l1d = sysctl_uint("hw.l1dcachesize");
        info.caches.l2 = sysctl_uint("hw.l2cachesize");
    }
    info.caches.l3 = sysctl_uint("hw.l3cachesize");
}

Status set_current_thread_affinity(std::span<const int> cpus) {
    // The arguments are checked as on other platforms, so a bad call fails the same way.
    if (cpus.empty()) {
        return Error{Errc::invalid_argument, "thread affinity: no CPUs given"};
    }
    for (const int cpu : cpus) {
        if (cpu < 0 || cpu >= cpu_info().logical_cpus) {
            return Error{Errc::invalid_argument,
                         std::format("thread affinity: CPU {} is out of range", cpu)};
        }
    }
    return Error{Errc::unsupported,
                 "thread affinity is not available on Apple platforms (QoS classes instead)"};
}

std::optional<int> current_cpu() noexcept {
    return std::nullopt;
}

} // namespace degitx::sys
