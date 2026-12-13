#pragma once

// The current process.
//
// Thread-safety: all functions are thread-safe.

#include <degitx/core/result.hpp>

#include <cstdint>
#include <string>

namespace degitx::sys {

// The OS process id (getpid / GetCurrentProcessId).
[[nodiscard]] std::uint64_t process_id() noexcept;

// The absolute UTF-8 path of the running executable, symbolic links resolved on Linux, Android
// and Apple (/proc/self/exe, _NSGetExecutablePath + realpath) and as loaded on Windows
// (GetModuleFileNameW).
[[nodiscard]] Result<std::string> executable_path();

} // namespace degitx::sys
