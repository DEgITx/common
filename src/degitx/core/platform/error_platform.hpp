#pragma once

// Private: OS-specific parts of error.cpp, implemented in error_windows.cpp / error_posix.cpp.

#include <degitx/core/error.hpp>

#include <cstdint>
#include <string>

namespace degitx::detail {

// Category of a Win32/WinSock code; Errc::unknown where Win32 codes do not exist.
[[nodiscard]] Errc platform_errc_from_win32(std::uint32_t error) noexcept;

// English system text of a Win32/WinSock code without the trailing period and line break;
// empty if the OS has no text for it (or is not Windows).
[[nodiscard]] std::string platform_win32_message(std::uint32_t error);

} // namespace degitx::detail
