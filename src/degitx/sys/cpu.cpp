#include <degitx/sys/cpu.hpp>
#include <degitx/sys/platform/cpu_platform.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <thread>

namespace degitx::sys {
namespace {

constexpr std::array<std::string_view, kCpuFeatureCount> kFeatureNames = {
    "sse2",       "sse3",       "ssse3",      "sse4_1",   "sse4_2",   "popcnt",   "pclmul",
    "aes",        "avx",        "avx2",       "fma",      "f16c",     "bmi1",     "bmi2",
    "sha",        "avx_vnni",   "avx512f",    "avx512dq", "avx512cd", "avx512bw", "avx512vl",
    "avx512vnni", "avx512bf16", "avx512fp16", "neon",     "crc32",    "pmull",    "sha1",
    "sha2",       "sha3",       "atomics",    "fp16",     "dotprod",  "i8mm",     "bf16",
    "sve",        "sve2",
};

// Counts from the cores, then fallbacks for whatever the OS did not tell.
void finish(CpuInfo& info) {
    if (!info.cores.empty()) {
        int max_class = info.cores.front().efficiency_class;
        int min_class = max_class;
        int logical = 0;
        for (const CpuCore& core : info.cores) {
            logical += static_cast<int>(core.logical_cpus.size());
            max_class = std::max(max_class, core.efficiency_class);
            min_class = std::min(min_class, core.efficiency_class);
        }
        info.logical_cpus = logical;
        info.physical_cores = static_cast<int>(info.cores.size());
        info.performance_cores =
            static_cast<int>(std::ranges::count(info.cores, max_class, &CpuCore::efficiency_class));
        info.efficiency_cores = info.physical_cores - info.performance_cores;
    }
    if (info.logical_cpus <= 0) {
        info.logical_cpus = std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    }
    if (info.physical_cores <= 0 || info.physical_cores > info.logical_cpus) {
        info.physical_cores = info.logical_cpus;
    }
    info.efficiency_cores = std::clamp(info.efficiency_cores, 0, info.physical_cores - 1);
    info.performance_cores = info.physical_cores - info.efficiency_cores;
}

} // namespace

std::string_view to_string(CpuFeature feature) noexcept {
    const auto index = static_cast<std::size_t>(feature);
    return index < kFeatureNames.size() ? kFeatureNames[index] : std::string_view("unknown");
}

std::string CpuFeatureSet::to_string() const {
    std::string out;
    for (std::size_t i = 0; i < kCpuFeatureCount; ++i) {
        const auto feature = static_cast<CpuFeature>(i);
        if (has(feature)) {
            if (!out.empty()) {
                out += ' ';
            }
            out += sys::to_string(feature);
        }
    }
    return out;
}

const CpuInfo& cpu_info() {
    static const CpuInfo kInfo = [] {
        CpuInfo info;
        info.logical_cpus = 0;
        info.physical_cores = 0;
        info.performance_cores = 0;
        detail::detect_cpu_features(info);
        detail::detect_cpu_topology(info);
        finish(info);
        return info;
    }();
    return kInfo;
}

} // namespace degitx::sys
