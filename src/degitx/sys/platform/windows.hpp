#pragma once

// Windows helpers shared by the platform sources of degitx::sys. Private.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <degitx/core/result.hpp>
#include <degitx/core/utf16.hpp>
#include <degitx/sys/file.hpp>

#include <windows.h>

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::sys::detail {

// A UTF-8 path or name as a NUL-terminated UTF-16 string for the W functions.
[[nodiscard]] inline Result<std::u16string> to_wide(std::string_view text) {
    if (text.find('\0') != std::string_view::npos) {
        return Error{Errc::invalid_argument,
                     std::format("'{}' contains a NUL byte", text.substr(0, text.find('\0')))};
    }
    Result<std::u16string> wide = utf8_to_utf16(text);
    if (!wide) {
        return std::move(wide).error().with_context("'{}'", text);
    }
    return wide;
}

// wchar_t and char16_t have the same size and representation on Windows.
[[nodiscard]] inline const wchar_t* wide_ptr(const std::u16string& text) noexcept {
    return reinterpret_cast<const wchar_t*>(text.c_str());
}
[[nodiscard]] inline wchar_t* wide_ptr(std::u16string& text) noexcept {
    return reinterpret_cast<wchar_t*>(text.data());
}

[[nodiscard]] inline HANDLE to_handle(NativeHandle handle) noexcept {
    return reinterpret_cast<HANDLE>(handle); // NOLINT(performance-no-int-to-ptr)
}
[[nodiscard]] inline NativeHandle from_handle(HANDLE handle) noexcept {
    return reinterpret_cast<NativeHandle>(handle);
}

// Closes a HANDLE on scope exit.
class UniqueHandle {
public:
    explicit UniqueHandle(HANDLE handle) noexcept : handle_(handle) {}
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&&) = delete;
    UniqueHandle& operator=(UniqueHandle&&) = delete;
    ~UniqueHandle() {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            ::CloseHandle(handle_);
        }
    }
    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] HANDLE release() noexcept { return std::exchange(handle_, nullptr); }

private:
    HANDLE handle_;
};

} // namespace degitx::sys::detail
