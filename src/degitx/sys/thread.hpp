#pragma once

// The current thread.
//
// Thread-safety: all functions act on the calling thread only.

#include <cstdint>
#include <string_view>

namespace degitx::sys {

// Names the calling thread for debuggers, profilers, crash dumps and `top -H`. Best effort:
// Linux and Android keep the first 15 bytes, Apple 63 (cut at a UTF-8 boundary); Windows uses
// SetThreadDescription. Failures are ignored.
void set_current_thread_name(std::string_view name);

// The OS id of the calling thread, as debuggers and logs show it: gettid (Linux, Android),
// GetCurrentThreadId (Windows), pthread_threadid_np (Apple). Unique among running threads;
// ids of exited threads are reused.
[[nodiscard]] std::uint64_t current_thread_id() noexcept;

} // namespace degitx::sys
