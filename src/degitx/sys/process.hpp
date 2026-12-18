#pragma once

// The current process, and the host it runs on.
//
// Thread-safety: all functions are thread-safe.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstdint>
#include <string>

namespace degitx::sys {

// The OS process id (getpid / GetCurrentProcessId).
[[nodiscard]] DEGITX_API std::uint64_t process_id() noexcept;

// The absolute UTF-8 path of the running executable, symbolic links resolved on Linux, Android
// and Apple (/proc/self/exe, _NSGetExecutablePath + realpath) and as loaded on Windows
// (GetModuleFileNameW).
[[nodiscard]] DEGITX_API Result<std::string> executable_path();

// The name of this host, as it was given to it ("build-7", sometimes with a domain): gethostname,
// the DNS host name on Windows. For display and for announcing the host; it need not resolve to
// an address, and phones tend to be "localhost".
[[nodiscard]] DEGITX_API Result<std::string> host_name();

} // namespace degitx::sys
