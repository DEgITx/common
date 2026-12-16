#pragma once

// UTF-8 <-> UTF-16, for the Windows API boundary (and other UTF-16 interfaces).
//
//   Result<std::u16string> wide = utf8_to_utf16(path);      // invalid UTF-8: an error
//   Result<std::string> text = utf16_to_utf8(wide_text);    // unpaired surrogate: an error
//   std::string name = utf16_to_utf8_lossy(wide_text);      // unpaired surrogate: U+FFFD
//
// Strict conversions fail with Errc::invalid_argument, naming the offset of the first invalid
// unit; they never guess. The lossy one is for text that is only displayed (window titles,
// environment values written by other programs), where Windows allows unpaired surrogates.
// On Windows, wchar_t and char16_t have the same representation, so the platform code passes
// these strings to the W functions directly.
// Pure functions; thread-safe as long as the caller does not modify the input concurrently.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <string>
#include <string_view>

namespace degitx {

[[nodiscard]] DEGITX_API Result<std::u16string> utf8_to_utf16(std::string_view text);
[[nodiscard]] DEGITX_API Result<std::string> utf16_to_utf8(std::u16string_view text);
[[nodiscard]] DEGITX_API std::string utf16_to_utf8_lossy(std::u16string_view text);

} // namespace degitx
