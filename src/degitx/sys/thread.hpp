#pragma once

// The current thread.
//
// Thread-safety: all functions act on the calling thread only.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace degitx::sys {

// Names the calling thread for debuggers, profilers, crash dumps and `top -H`. Best effort:
// Linux and Android keep the first 15 bytes, Apple 63 (cut at a UTF-8 boundary); Windows uses
// SetThreadDescription. Failures are ignored.
DEGITX_API void set_current_thread_name(std::string_view name);

// The OS id of the calling thread, as debuggers and logs show it: gettid (Linux, Android),
// GetCurrentThreadId (Windows), pthread_threadid_np (Apple). Unique among running threads;
// ids of exited threads are reused.
[[nodiscard]] DEGITX_API std::uint64_t current_thread_id() noexcept;

// Restricts the calling thread to the given logical CPUs (numbers as in CpuInfo::cores).
// Errc::invalid_argument for an empty set or a CPU out of range; Windows: all CPUs must be in one
// processor group (64 CPUs). Apple: Errc::unsupported (the OS schedules by QoS class instead).
[[nodiscard]] DEGITX_API Status set_current_thread_affinity(std::span<const int> cpus);

// The logical CPU the calling thread is running on right now (it may move at any time), or
// nullopt where the OS does not tell (Apple).
[[nodiscard]] DEGITX_API std::optional<int> current_cpu() noexcept;

} // namespace degitx::sys
