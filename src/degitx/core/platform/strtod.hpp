#pragma once

// Private: strtod in the "C" locale, for standard libraries without std::from_chars for double
// (libc++ before 20, i.e. Apple and NDK r28). Implemented in strtod_posix.cpp.

namespace degitx::detail {

// std::strtod with '.' as the decimal point whatever setlocale() says. Thread-safe.
[[nodiscard]] double strtod_c_locale(const char* text, char** end) noexcept;

} // namespace degitx::detail
