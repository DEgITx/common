#pragma once

// CPU detection steps implemented per platform. Private to degitx::sys.

#include <degitx/sys/cpu.hpp>

namespace degitx::sys::detail {

// arch, vendor, brand, features.
void detect_cpu_features(CpuInfo& info);

// cores with their classes (Windows, Linux, Android) or the counts (Apple), and caches.
// Leaves counts at 0 when the OS does not tell; cpu_info() then falls back.
void detect_cpu_topology(CpuInfo& info);

// x64 only (cpu_x64.cpp): vendor, brand and features from CPUID / XGETBV.
void detect_x64_features(CpuInfo& info);

} // namespace degitx::sys::detail
