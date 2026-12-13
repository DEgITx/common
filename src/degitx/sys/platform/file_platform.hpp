#pragma once

// Steps of write_file_atomic that differ between platforms. Private to degitx::sys.

#include <degitx/core/result.hpp>
#include <degitx/sys/file.hpp>

#include <string_view>

namespace degitx::sys::detail {

// POSIX: gives `file` the permission bits of `target` if it exists. Windows: nothing (a new
// file inherits the directory's ACL, as the replaced one usually did).
[[nodiscard]] Status copy_permissions(std::string_view target, File& file);

// POSIX: fsyncs the directory that contains `path`, making a rename durable. Windows: nothing
// (MOVEFILE_WRITE_THROUGH already waits for it).
[[nodiscard]] Status sync_parent_directory(std::string_view path);

} // namespace degitx::sys::detail
