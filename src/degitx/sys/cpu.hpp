#pragma once

// The CPU: instruction set extensions, cores (including hybrid performance / efficiency
// cores) and cache sizes.
//
//   const sys::CpuInfo& cpu = sys::cpu_info();
//   std::size_t workers = cpu.performance_cores;             // e.g. for a CPU-bound pool
//   if (cpu.features.has(sys::CpuFeature::avx2)) { ... }
//
// Detected once, on first use, and immutable afterwards (hardware facts, not mutable state).
// Sources: CPUID / XGETBV on x64 and x86 (an extension counts only when the OS saves its
// registers), getauxval and sysfs on Linux and Android, sysctl on Apple, IsProcessorFeaturePresent
// and GetLogicalProcessorInformationEx on Windows.
//
// Logical CPU numbers are those the OS uses for affinity: the sysfs numbers on Linux and Android,
// processor group * 64 + bit on Windows. Only CPUs this process may run on are counted on Linux
// and Android (containers and cgroups restrict the set). Thread-safety: cpu_info() is safe to
// call from any thread.

#include <degitx/core/export.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace degitx::sys {

enum class CpuArch : std::uint8_t {
    x64,
    arm64,
    x86, // 32-bit x86
    arm  // 32-bit arm (ARMv7-A, or an ARMv8 core in AArch32 mode)
};

enum class CpuFeature : std::uint8_t {
    // x64 and x86
    sse2,
    sse3,
    ssse3,
    sse4_1,
    sse4_2,
    popcnt,
    pclmul,
    aes, // also arm (FEAT_AES)
    avx,
    avx2,
    fma,
    f16c,
    bmi1,
    bmi2,
    sha, // SHA-1 and SHA-256 (SHA-NI)
    avx_vnni,
    avx512f,
    avx512dq,
    avx512cd,
    avx512bw,
    avx512vl,
    avx512vnni,
    avx512bf16,
    avx512fp16,
    // arm64; 32-bit arm reports neon, crc32, pmull, sha1, sha2, fp16, dotprod, i8mm, bf16
    neon,
    crc32,
    pmull,
    sha1,
    sha2,
    sha3,
    atomics, // LSE
    fp16,    // half-precision SIMD arithmetic
    dotprod,
    i8mm,
    bf16,
    sve,
    sve2,
};

inline constexpr std::size_t kCpuFeatureCount = static_cast<std::size_t>(CpuFeature::sve2) + 1;

// The lowercase name, as in /proc/cpuinfo where it exists ("sse4_2", "avx512f", "dotprod").
[[nodiscard]] DEGITX_API std::string_view to_string(CpuFeature feature) noexcept;

class CpuFeatureSet {
public:
    [[nodiscard]] constexpr bool has(CpuFeature feature) const noexcept {
        return (bits_ & bit(feature)) != 0;
    }
    constexpr void set(CpuFeature feature, bool present = true) noexcept {
        bits_ = present ? (bits_ | bit(feature)) : (bits_ & ~bit(feature));
    }
    [[nodiscard]] constexpr bool empty() const noexcept { return bits_ == 0; }
    // Names of the present features separated by spaces, in declaration order (for logs).
    [[nodiscard]] DEGITX_API std::string to_string() const;

    friend constexpr bool operator==(CpuFeatureSet, CpuFeatureSet) noexcept = default;

private:
    static constexpr std::uint64_t bit(CpuFeature feature) noexcept {
        return std::uint64_t{1} << static_cast<unsigned>(feature);
    }
    std::uint64_t bits_ = 0;
};

struct CpuCore {
    std::vector<int> logical_cpus; // SMT siblings: one or two
    // Relative speed: higher is faster; every core has the same class on non-hybrid CPUs.
    int efficiency_class = 0;
};

struct CpuCaches {
    // Bytes, as seen by a performance core; 0 when the OS does not tell.
    std::uint64_t l1d = 0;
    std::uint64_t l2 = 0;
    std::uint64_t l3 = 0;
};

struct CpuInfo {
    CpuArch arch = CpuArch::x64;
    std::string vendor; // "GenuineIntel", "AuthenticAMD", "Apple", "Qualcomm", ...; may be empty
    std::string brand;  // the model name, e.g. "Apple M2"; may be empty (many arm64 Linux systems)
    CpuFeatureSet features;
    int logical_cpus = 1;      // >= physical_cores
    int physical_cores = 1;    // == performance_cores + efficiency_cores
    int performance_cores = 1; // the fastest class; all cores on non-hybrid CPUs
    int efficiency_cores = 0;
    // Physical cores with their logical CPUs, in OS order. Empty on Apple platforms, which do not
    // expose the mapping.
    std::vector<CpuCore> cores;
    CpuCaches caches;
};

[[nodiscard]] DEGITX_API const CpuInfo& cpu_info();

} // namespace degitx::sys
