// Linux and Android: sysfs for the topology, getauxval for arm features.

#include <degitx/core/parse.hpp>
#include <degitx/core/platform.hpp>
#include <degitx/core/strings.hpp>
#include <degitx/sys/cpu.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/platform/cpu_platform.hpp>
#include <degitx/sys/thread.hpp>

#include <sched.h>
#if DEGITX_ARCH_ARM_FAMILY
#include <sys/auxv.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::sys {
namespace {

// A small sysfs / procfs file without the trailing newline; nullopt if unreadable.
std::optional<std::string> read_text(const std::string& path) {
    Result<std::string> text = read_file(path, 1 << 20);
    if (!text) {
        return std::nullopt;
    }
    return std::string(trim(*text));
}

std::optional<long long> to_integer(std::string_view text) {
    const Result<long long> value = parse_int<long long>(trim(text));
    return value ? std::optional<long long>(*value) : std::nullopt;
}

// The kernel's CPU list format: "0-3,8,10-11".
std::vector<int> parse_cpu_list(std::string_view text) {
    std::vector<int> cpus;
    for (const std::string_view item : split(trim(text), ',')) {
        const auto [first_text, last_text] = split_once(item, '-').value_or(
            std::pair<std::string_view, std::string_view>{item, item});
        const std::optional<long long> first = to_integer(first_text);
        const std::optional<long long> last = to_integer(last_text);
        if (first && last && *first >= 0 && *first <= *last && *last < (1 << 16)) {
            for (long long cpu = *first; cpu <= *last; ++cpu) {
                cpus.push_back(static_cast<int>(cpu));
            }
        }
    }
    return cpus;
}

// Cache sizes: "48K", "3072K", "30M".
std::uint64_t parse_cache_size(std::string_view text) {
    std::uint64_t multiplier = 1;
    if (text.ends_with('K')) {
        multiplier = 1024;
        text.remove_suffix(1);
    } else if (text.ends_with('M')) {
        multiplier = std::uint64_t{1024} * 1024;
        text.remove_suffix(1);
    }
    return parse_int<std::uint64_t>(text).value_or(0) * multiplier;
}

std::string cpu_dir(int cpu) {
    return std::format("/sys/devices/system/cpu/cpu{}", cpu);
}

#if DEGITX_ARCH_ARM_FAMILY
std::string_view implementer_name(unsigned long code) {
    switch (code) {
    case 0x41:
        return "ARM";
    case 0x42:
        return "Broadcom";
    case 0x46:
        return "Fujitsu";
    case 0x48:
        return "HiSilicon";
    case 0x4E:
        return "NVIDIA";
    case 0x51:
        return "Qualcomm";
    case 0x53:
        return "Samsung";
    case 0x61:
        return "Apple";
    case 0x6D:
        return "Microsoft";
    case 0xC0:
        return "Ampere";
    default:
        return {};
    }
}

void read_cpuinfo(CpuInfo& info) {
    const std::string text = read_text("/proc/cpuinfo").value_or("");
    for (const std::string_view line : split(text, '\n')) {
        const auto pair = split_once(line, ':');
        if (!pair) {
            continue;
        }
        const std::string_view key = trim(pair->first);
        const std::string_view value = trim(pair->second);
        if ((key == "model name" || key == "Hardware") && info.brand.empty()) {
            info.brand = value;
        } else if (key == "CPU implementer" && info.vendor.empty()) {
            const std::string_view hex =
                value.starts_with("0x") ? value.substr(2) : std::string_view{};
            info.vendor = implementer_name(parse_int<unsigned long>(hex, 16).value_or(0));
        }
    }
}
#endif

} // namespace

void detail::detect_cpu_features(CpuInfo& info) {
#if DEGITX_ARCH_X86_FAMILY
    detect_x86_features(info);
#elif DEGITX_ARCH_ARM32
    info.arch = CpuArch::arm;
    read_cpuinfo(info);
    // Bits of AT_HWCAP / AT_HWCAP2 from the arm (32-bit) <asm/hwcap.h>; the crypto and CRC
    // instructions are reported when an ARMv8 core runs AArch32 code.
    const unsigned long hwcap = ::getauxval(AT_HWCAP);
    const unsigned long hwcap2 = ::getauxval(AT_HWCAP2);
    const auto has = [](unsigned long caps, unsigned index) {
        return ((caps >> index) & 1U) != 0;
    };
    CpuFeatureSet& f = info.features;
    f.set(CpuFeature::neon, has(hwcap, 12));
    f.set(CpuFeature::fp16, has(hwcap, 23)); // ASIMDHP
    f.set(CpuFeature::dotprod, has(hwcap, 24));
    f.set(CpuFeature::bf16, has(hwcap, 26));
    f.set(CpuFeature::i8mm, has(hwcap, 27));
    f.set(CpuFeature::aes, has(hwcap2, 0));
    f.set(CpuFeature::pmull, has(hwcap2, 1));
    f.set(CpuFeature::sha1, has(hwcap2, 2));
    f.set(CpuFeature::sha2, has(hwcap2, 3));
    f.set(CpuFeature::crc32, has(hwcap2, 4));
#else
    info.arch = CpuArch::arm64;
    read_cpuinfo(info);
    // Bits of AT_HWCAP / AT_HWCAP2 from the arm64 <asm/hwcap.h>, spelled out because older
    // headers lack some of them.
    const unsigned long hwcap = ::getauxval(AT_HWCAP);
    const unsigned long hwcap2 = ::getauxval(AT_HWCAP2);
    const auto has = [](unsigned long caps, unsigned index) {
        return ((caps >> index) & 1U) != 0;
    };
    CpuFeatureSet& f = info.features;
    f.set(CpuFeature::neon, has(hwcap, 1));
    f.set(CpuFeature::aes, has(hwcap, 3));
    f.set(CpuFeature::pmull, has(hwcap, 4));
    f.set(CpuFeature::sha1, has(hwcap, 5));
    f.set(CpuFeature::sha2, has(hwcap, 6));
    f.set(CpuFeature::crc32, has(hwcap, 7));
    f.set(CpuFeature::atomics, has(hwcap, 8));
    f.set(CpuFeature::fp16, has(hwcap, 10));
    f.set(CpuFeature::sha3, has(hwcap, 17));
    f.set(CpuFeature::dotprod, has(hwcap, 20));
    f.set(CpuFeature::sve, has(hwcap, 22));
    f.set(CpuFeature::sve2, has(hwcap2, 1));
    f.set(CpuFeature::i8mm, has(hwcap2, 13));
    f.set(CpuFeature::bf16, has(hwcap2, 14));
#endif
}

void detail::detect_cpu_topology(CpuInfo& info) {
    std::vector<int> online =
        parse_cpu_list(read_text("/sys/devices/system/cpu/online").value_or(""));
    // Only CPUs this process may run on.
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (::sched_getaffinity(0, sizeof(allowed), &allowed) == 0) {
        std::erase_if(online, [&](int cpu) {
            // glibc's CPU_* macros take a size_t.
            return cpu < 0 || cpu >= CPU_SETSIZE ||
                   !CPU_ISSET(static_cast<std::size_t>(cpu), &allowed);
        });
    }
    if (online.empty()) {
        return; // no sysfs (a restricted sandbox): cpu_info() falls back
    }

    // Efficiency classes: Intel hybrid CPUs list their P-cores under cpu_core; arm big.LITTLE
    // systems give each CPU a capacity.
    std::map<int, int> cpu_class;
    if (const std::optional<std::string> p_cores = read_text("/sys/devices/cpu_core/cpus")) {
        for (const int cpu : parse_cpu_list(*p_cores)) {
            cpu_class[cpu] = 1;
        }
    } else {
        std::map<int, long long> capacity;
        std::set<long long> levels;
        for (const int cpu : online) {
            if (const auto value =
                    to_integer(read_text(cpu_dir(cpu) + "/cpu_capacity").value_or(""))) {
                capacity[cpu] = *value;
                levels.insert(*value);
            }
        }
        if (levels.size() > 1) {
            const std::vector<long long> ranks(levels.begin(), levels.end());
            for (const auto& [cpu, value] : capacity) {
                cpu_class[cpu] =
                    static_cast<int>(std::ranges::lower_bound(ranks, value) - ranks.begin());
            }
        }
    }

    // Physical cores: CPUs with the same sibling list.
    std::map<std::string, std::size_t> core_of;
    for (const int cpu : online) {
        std::optional<std::string> siblings = read_text(cpu_dir(cpu) + "/topology/core_cpus_list");
        if (!siblings) {
            siblings = read_text(cpu_dir(cpu) + "/topology/thread_siblings_list");
        }
        const std::string key = siblings.value_or(std::to_string(cpu));
        const auto [it, inserted] = core_of.try_emplace(key, info.cores.size());
        if (inserted) {
            CpuCore core;
            const auto found = cpu_class.find(cpu);
            core.efficiency_class = found != cpu_class.end() ? found->second : 0;
            info.cores.push_back(std::move(core));
        }
        info.cores[it->second].logical_cpus.push_back(cpu);
    }

    // Caches of the first CPU of a fastest core.
    const auto fastest = std::ranges::max_element(info.cores, {}, &CpuCore::efficiency_class);
    const int cpu = fastest->logical_cpus.front();
    for (int index = 0; index < 16; ++index) {
        const std::string dir = std::format("{}/cache/index{}", cpu_dir(cpu), index);
        const std::optional<std::string> level = read_text(dir + "/level");
        if (!level) {
            break;
        }
        const std::string type = read_text(dir + "/type").value_or("");
        const std::uint64_t size = parse_cache_size(read_text(dir + "/size").value_or(""));
        if (*level == "1" && (type == "Data" || type == "Unified")) {
            info.caches.l1d = size;
        } else if (*level == "2") {
            info.caches.l2 = size;
        } else if (*level == "3") {
            info.caches.l3 = size;
        }
    }
}

Status set_current_thread_affinity(std::span<const int> cpus) {
    if (cpus.empty()) {
        return Error{Errc::invalid_argument, "thread affinity: no CPUs given"};
    }
    cpu_set_t set;
    CPU_ZERO(&set);
    for (const int cpu : cpus) {
        if (cpu < 0 || cpu >= CPU_SETSIZE) {
            return Error{Errc::invalid_argument,
                         std::format("thread affinity: CPU {} is out of range", cpu)};
        }
        CPU_SET(static_cast<std::size_t>(cpu), &set);
    }
    if (::sched_setaffinity(0, sizeof(set), &set) != 0) { // 0: the calling thread
        return last_os_error().with_context("sched_setaffinity");
    }
    return {};
}

std::optional<int> current_cpu() noexcept {
    const int cpu = ::sched_getcpu();
    return cpu >= 0 ? std::optional<int>(cpu) : std::nullopt;
}

} // namespace degitx::sys
