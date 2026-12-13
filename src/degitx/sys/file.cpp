#include <degitx/core/platform.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/platform/file_platform.hpp>
#include <degitx/sys/random.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace degitx::sys {
namespace {

constexpr std::size_t kFirstChunk = 4096;

Error limit_error(std::string_view path, std::size_t max_size) {
    return Error{Errc::limit_exceeded,
                 std::format("reading '{}': larger than the limit of {} bytes", path, max_size)};
}

} // namespace

Result<std::string> read_file(std::string_view path, std::size_t max_size) {
    DEGITX_TRY_ASSIGN(File file, File::open(path, OpenMode::read));
    // The size is a hint: files in /proc report 0, a file may grow while it is read.
    std::size_t capacity = kFirstChunk;
    if (const Result<std::uint64_t> size = file.size(); size && *size > 0) {
        if (*size > max_size) {
            return limit_error(path, max_size);
        }
        capacity = static_cast<std::size_t>(*size) + 1; // + 1 to see the end without growing
    }
    // Reading max_size + 1 bytes is enough to detect an oversized file.
    const std::size_t ceiling =
        max_size == std::numeric_limits<std::size_t>::max() ? max_size : max_size + 1;

    std::string out;
    std::size_t used = 0;
    for (;;) {
        if (used == out.size()) {
            if (used > max_size) {
                return limit_error(path, max_size);
            }
            std::size_t next = capacity;
            if (used != 0) {
                next = used > std::numeric_limits<std::size_t>::max() / 2
                           ? std::numeric_limits<std::size_t>::max()
                           : used * 2;
            }
            out.resize(std::min(next, ceiling));
        }
        const auto free = std::as_writable_bytes(std::span(out).subspan(used));
        Result<std::size_t> count = file.read(free);
        if (!count) {
            return std::move(count).error().with_context("reading '{}'", path);
        }
        if (*count == 0) {
            break;
        }
        used += *count;
    }
    if (used > max_size) {
        return limit_error(path, max_size);
    }
    out.resize(used);
    return out;
}

Status write_file(std::string_view path, std::string_view bytes) {
    DEGITX_TRY_ASSIGN(File file, File::open(path, OpenMode::write));
    Status status = file.write(bytes);
    if (status) {
        status = file.close();
    }
    if (!status) {
        return std::move(status).error().with_context("writing '{}'", path);
    }
    return {};
}

Status write_file_atomic(std::string_view path, std::string_view bytes) {
    const std::string temp = std::format("{}.{:016x}.tmp", path, secure_random_u64());
    DEGITX_TRY_ASSIGN(File file, File::open(temp, OpenMode::create_new));
    Status status = detail::copy_permissions(path, file);
    if (status) {
        status = file.write(bytes);
    }
    if (status) {
        status = file.sync();
    }
    if (status) {
        status = file.close();
    }
    if (status) {
        status = rename_file(temp, path);
    }
    if (!status) {
        file = File{}; // closed before removing: Windows cannot delete an open file otherwise
        static_cast<void>(remove_file(temp));
        return std::move(status).error().with_context("replacing '{}'", path);
    }
    return detail::sync_parent_directory(path);
}

Status create_directories(std::string_view path) {
    // std::filesystem::path would throw on these instead of failing.
    if (path.find('\0') != std::string_view::npos || !utf8_is_valid(path)) {
        return Error{Errc::invalid_argument, std::format("creating directory '{}': invalid path",
                                                         path.substr(0, path.find('\0')))};
    }
    std::error_code code;
    std::filesystem::create_directories(
        std::filesystem::path(std::u8string(path.begin(), path.end())), code);
    if (!code) {
        return {};
    }
    // system_category holds the native code: GetLastError() values on Windows, errno elsewhere.
    Error error = Error::from_errno(code.value());
    if (DEGITX_OS_WINDOWS && code.category() == std::system_category()) {
        error = Error::from_win32(static_cast<std::uint32_t>(code.value()));
    }
    return std::move(error).with_context("creating directory '{}'", path);
}

} // namespace degitx::sys
