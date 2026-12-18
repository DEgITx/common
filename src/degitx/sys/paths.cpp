#include <degitx/core/platform.hpp>
#include <degitx/sys/paths.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace degitx::sys {
namespace {

constexpr bool is_separator(char c) noexcept {
    return c == '/' || (DEGITX_OS_WINDOWS && c == '\\');
}

// The length of "/" or "C:\" at the start of `path`, or of the "C:" of "C:a".
constexpr std::size_t root_length(std::string_view path) noexcept {
    std::size_t length = 0;
    if (DEGITX_OS_WINDOWS && path.size() >= 2 && path[1] == ':') {
        length = 2;
    }
    while (length < path.size() && is_separator(path[length])) {
        ++length;
    }
    return length;
}

constexpr std::string_view without_trailing_separators(std::string_view path) noexcept {
    const std::size_t root = root_length(path);
    while (path.size() > root && is_separator(path.back())) {
        path.remove_suffix(1);
    }
    return path;
}

// Where the last component of `path`, which has no trailing separators, starts.
constexpr std::size_t name_start(std::string_view path) noexcept {
    const std::size_t root = root_length(path);
    std::size_t start = path.size();
    while (start > root && !is_separator(path[start - 1])) {
        --start;
    }
    return start;
}

} // namespace

std::string join_path(std::string_view directory, std::string_view relative) {
    if (directory.empty()) {
        return std::string(relative);
    }
    while (!relative.empty() && is_separator(relative.front())) {
        relative.remove_prefix(1);
    }
    std::string path;
    path.reserve(directory.size() + 1 + relative.size());
    path += directory;
    if (!relative.empty()) {
        if (!is_separator(directory.back())) {
            path += '/';
        }
        path += relative;
    }
    return path;
}

std::string_view parent_path(std::string_view path) noexcept {
    path = without_trailing_separators(path);
    const std::size_t start = name_start(path);
    if (start == path.size()) {
        return {}; // a root, or nothing
    }
    return without_trailing_separators(path.substr(0, start));
}

std::string_view file_name(std::string_view path) noexcept {
    path = without_trailing_separators(path);
    return path.substr(name_start(path));
}

} // namespace degitx::sys
