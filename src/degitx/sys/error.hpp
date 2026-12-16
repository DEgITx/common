#pragma once

// The calling thread's last OS error.
//
//   if (::SomeCall(...) == 0) {
//       return sys::last_os_error().with_context("SomeCall");
//   }
//
// GetLastError() on Windows, errno elsewhere, as an Error with its native code and the Errc
// category of errc_from_win32 / errc_from_errno. Read it right after the failing call: any
// later OS or C library call may overwrite the value. Thread-safety: both are per thread.

#include <degitx/core/error.hpp>
#include <degitx/core/export.hpp>

namespace degitx::sys {

[[nodiscard]] DEGITX_API Error last_os_error() noexcept;

} // namespace degitx::sys
