#include <degitx/core/platform.hpp>
#include <degitx/sys/cpu.hpp>
#include <degitx/sys/thread.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace degitx::sys {
namespace {

TEST(CpuTest, CountsAreConsistent) {
    const CpuInfo& cpu = cpu_info();
    EXPECT_EQ(&cpu, &cpu_info()); // detected once
    EXPECT_GE(cpu.physical_cores, 1);
    EXPECT_GE(cpu.logical_cpus, cpu.physical_cores);
    EXPECT_GE(cpu.performance_cores, 1);
    EXPECT_GE(cpu.efficiency_cores, 0);
    EXPECT_EQ(cpu.performance_cores + cpu.efficiency_cores, cpu.physical_cores);
    if (!cpu.cores.empty()) {
        EXPECT_EQ(static_cast<int>(cpu.cores.size()), cpu.physical_cores);
        std::set<int> seen;
        for (const CpuCore& core : cpu.cores) {
            EXPECT_FALSE(core.logical_cpus.empty());
            for (const int logical : core.logical_cpus) {
                EXPECT_GE(logical, 0);
                EXPECT_TRUE(seen.insert(logical).second) << "CPU " << logical << " twice";
            }
        }
        EXPECT_EQ(static_cast<int>(seen.size()), cpu.logical_cpus);
    }
    // What this machine has, for the test log.
    std::cout << "cpu: " << cpu.vendor << " / " << cpu.brand << "; " << cpu.physical_cores
              << " cores (" << cpu.performance_cores << " P + " << cpu.efficiency_cores << " E), "
              << cpu.logical_cpus << " threads; L1d " << cpu.caches.l1d << ", L2 " << cpu.caches.l2
              << ", L3 " << cpu.caches.l3 << "\nfeatures: " << cpu.features.to_string() << '\n';
}

TEST(CpuTest, BaselineFeatures) {
    const CpuInfo& cpu = cpu_info();
#if DEGITX_ARCH_X86_FAMILY
    EXPECT_EQ(cpu.arch, DEGITX_ARCH_X64 ? CpuArch::x64 : CpuArch::x86);
    EXPECT_TRUE(cpu.features.has(CpuFeature::sse2)); // part of x86-64, required on x86
    EXPECT_FALSE(cpu.vendor.empty());
    EXPECT_FALSE(cpu.features.has(CpuFeature::neon));
    // AVX2 implies AVX (both need the OS to save YMM state).
    if (cpu.features.has(CpuFeature::avx2)) {
        EXPECT_TRUE(cpu.features.has(CpuFeature::avx));
    }
#elif DEGITX_ARCH_ARM32
    EXPECT_EQ(cpu.arch, CpuArch::arm);
    EXPECT_FALSE(cpu.features.has(CpuFeature::sse2));
    EXPECT_FALSE(cpu.features.has(CpuFeature::sve));
#else
    EXPECT_EQ(cpu.arch, CpuArch::arm64);
    EXPECT_TRUE(cpu.features.has(CpuFeature::neon)); // part of ARMv8-A
    EXPECT_FALSE(cpu.features.has(CpuFeature::sse2));
#endif
}

TEST(CpuTest, FeatureNames) {
    std::set<std::string_view> names;
    for (std::size_t i = 0; i < kCpuFeatureCount; ++i) {
        const std::string_view name = to_string(static_cast<CpuFeature>(i));
        EXPECT_FALSE(name.empty());
        EXPECT_NE(name, "unknown");
        EXPECT_TRUE(names.insert(name).second) << name;
    }
    EXPECT_EQ(to_string(CpuFeature::sse4_2), "sse4_2");
    EXPECT_EQ(to_string(CpuFeature::sve2), "sve2");

    CpuFeatureSet set;
    EXPECT_TRUE(set.empty());
    EXPECT_EQ(set.to_string(), "");
    set.set(CpuFeature::avx2);
    set.set(CpuFeature::sse2);
    EXPECT_EQ(set.to_string(), "sse2 avx2");
    set.set(CpuFeature::avx2, false);
    EXPECT_FALSE(set.has(CpuFeature::avx2));
    EXPECT_TRUE(set.has(CpuFeature::sse2));
}

TEST(ThreadAffinityTest, PinsTheCallingThread) {
    const CpuInfo& cpu = cpu_info();
    EXPECT_FALSE(set_current_thread_affinity({}));
    const std::vector<int> negative{-1};
    EXPECT_EQ(set_current_thread_affinity(negative).error().code(), Errc::invalid_argument);
#if DEGITX_OS_APPLE
    const std::vector<int> any{0};
    EXPECT_EQ(set_current_thread_affinity(any).error().code(), Errc::unsupported);
    EXPECT_FALSE(current_cpu().has_value());
    static_cast<void>(cpu);
#else
    ASSERT_FALSE(cpu.cores.empty());
    // A separate thread, so the test process keeps its affinity.
    const int target = cpu.cores.back().logical_cpus.front();
    Status status;
    std::optional<int> seen;
    std::thread thread([&] {
        const std::vector<int> cpus{target};
        status = set_current_thread_affinity(cpus);
        seen = current_cpu();
    });
    thread.join();
    ASSERT_TRUE(status) << status.error().message();
    EXPECT_EQ(seen, target);
#endif
}

} // namespace
} // namespace degitx::sys
