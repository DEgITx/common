#pragma once

// Shared checks for paths.hpp. Private to degitx::sys.

#include <degitx/core/result.hpp>

#include <format>
#include <string_view>

namespace degitx::sys::detail {

// `app` must be one non-empty path component.
[[nodiscard]] inline Status check_app_name(std::string_view app) {
    if (app.empty() || app == "." || app == ".." ||
        app.find_first_of(std::string_view("/\\:\0", 4)) != std::string_view::npos) {
        return Error{Errc::invalid_argument,
                     std::format("'{}' is not a valid application directory name",
                                 app.substr(0, app.find('\0')))};
    }
    return {};
}

} // namespace degitx::sys::detail
