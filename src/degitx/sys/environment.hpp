#pragma once

// Environment variables.
//
//   std::string home = sys::get_env("HOME").value_or("");
//
// Values are UTF-8. On Windows they are read as UTF-16; unpaired surrogates (which Windows
// allows) become U+FFFD. Names are case-insensitive on Windows and case-sensitive elsewhere.
// There is deliberately no setter: setenv is not thread-safe on POSIX (it races with every
// getenv in the process, including those inside the C library); pass settings explicitly
// instead. Thread-safety: safe as long as nothing in the process modifies the environment.

#include <degitx/core/export.hpp>

#include <optional>
#include <string>
#include <string_view>

namespace degitx::sys {

// The value of `name`, or nullopt if it is not set (or `name` is empty or contains '=' or NUL).
[[nodiscard]] DEGITX_API std::optional<std::string> get_env(std::string_view name);

} // namespace degitx::sys
