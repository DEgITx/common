#pragma once

// POSIX helpers shared by the platform sources of degitx::sys. Private.

#include <degitx/core/result.hpp>

#include <fcntl.h>
#include <sys/types.h>

#include <cerrno>
#include <format>
#include <string>
#include <string_view>

namespace degitx::sys::detail {

// A UTF-8 path as a NUL-terminated string; an embedded NUL is an error.
[[nodiscard]] inline Result<std::string> to_c_path(std::string_view path) {
    if (path.find('\0') != std::string_view::npos) {
        return Error{Errc::invalid_argument,
                     std::format("'{}' contains a NUL byte", path.substr(0, path.find('\0')))};
    }
    return std::string(path);
}

// Calls `call` again while it fails with EINTR.
template <class Call>
auto retry_on_eintr(Call call) {
    for (;;) {
        auto result = call();
        if (result != -1 || errno != EINTR) {
            return result;
        }
    }
}

// open(2) with EINTR retried; new files get `mode` before the umask.
[[nodiscard]] inline int open_fd(const std::string& path, int flags, mode_t mode = 0) {
    return retry_on_eintr([&] {
        return ::open(path.c_str(), flags, mode); // NOLINT(cppcoreguidelines-pro-type-vararg)
    });
}

} // namespace degitx::sys::detail
