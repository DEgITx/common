#pragma once

// Steps of replacing a file that differ between platforms. Private to degitx::sys.

#include <degitx/core/result.hpp>
#include <degitx/sys/file.hpp>

#include <string_view>

namespace degitx::sys::detail {

// Creates `path` for writing (Errc::already_exists if it exists). POSIX: with 0600 for
// owner_only, otherwise the permission bits of `like` if that file exists, and it never has wider
// ones, not even before the first write. Windows: `like` and `access` change nothing (a new file
// inherits the directory's ACL, as the replaced one usually did).
[[nodiscard]] Result<File> create_like(std::string_view path, std::string_view like,
                                       FileAccess access);

// POSIX: fsyncs the directory that contains `path`, making a rename durable. Windows: nothing
// (MOVEFILE_WRITE_THROUGH already waits for it).
[[nodiscard]] Status sync_parent_directory(std::string_view path);

} // namespace degitx::sys::detail
