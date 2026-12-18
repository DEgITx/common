#include <degitx/core/assert.hpp>
#include <degitx/core/utf16.hpp>
#include <degitx/sys/environment.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/platform/windows.hpp>
#include <degitx/sys/process.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/sys/thread.hpp>

#include <bcrypt.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace degitx::sys {

Error last_os_error() noexcept {
    return Error::from_win32(::GetLastError());
}

std::optional<std::string> get_env(std::string_view name) {
    if (name.empty() || name.find('=') != std::string_view::npos) {
        return std::nullopt;
    }
    Result<std::u16string> wide_name = detail::to_wide(name);
    if (!wide_name) {
        return std::nullopt;
    }
    std::u16string value(64, u'\0');
    for (;;) {
        ::SetLastError(ERROR_SUCCESS);
        const DWORD length =
            ::GetEnvironmentVariableW(detail::wide_ptr(*wide_name), detail::wide_ptr(value),
                                      static_cast<DWORD>(value.size()));
        if (length == 0) {
            if (::GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
                return std::nullopt;
            }
            return std::string(); // set and empty
        }
        if (length < value.size()) {
            value.resize(length);
            return utf16_to_utf8_lossy(value);
        }
        value.resize(length); // the required size, including the terminator
    }
}

void secure_random(std::span<std::byte> out) {
    while (!out.empty()) {
        const std::size_t chunk = std::min<std::size_t>(out.size(), ULONG{0xFFFFFFFF});
        const NTSTATUS status =
            ::BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(out.data()),
                              static_cast<ULONG>(chunk), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        DEGITX_CHECK_MSG(status >= 0, "BCryptGenRandom failed: NTSTATUS {:#x}",
                         static_cast<std::uint32_t>(status));
        out = out.subspan(chunk);
    }
}

std::uint64_t process_id() noexcept {
    return ::GetCurrentProcessId();
}

Result<std::string> executable_path() {
    std::u16string path(MAX_PATH, u'\0');
    for (;;) {
        const DWORD length =
            ::GetModuleFileNameW(nullptr, detail::wide_ptr(path), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return last_os_error().with_context("GetModuleFileNameW");
        }
        if (length < path.size()) { // otherwise truncated
            path.resize(length);
            return utf16_to_utf8(path);
        }
        path.resize(path.size() * 2);
    }
}

Result<std::string> host_name() {
    DWORD size = 0; // with the terminator in the first call, without it in the second
    ::GetComputerNameExW(ComputerNameDnsHostname, nullptr, &size);
    std::u16string name(size, u'\0');
    if (::GetComputerNameExW(ComputerNameDnsHostname, detail::wide_ptr(name), &size) == 0) {
        return last_os_error().with_context("GetComputerNameExW");
    }
    name.resize(size);
    return utf16_to_utf8(name);
}

void set_current_thread_name(std::string_view name) {
    const std::u16string wide = utf8_to_utf16(name).value_or(std::u16string());
    ::SetThreadDescription(::GetCurrentThread(), detail::wide_ptr(wide));
}

std::uint64_t current_thread_id() noexcept {
    return ::GetCurrentThreadId();
}

} // namespace degitx::sys
