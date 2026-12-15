#include <degitx/core/platform.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/mapped_file.hpp>
#include <degitx/sys/platform/file_platform.hpp>
#include <degitx/sys/platform/posix.hpp>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::sys {
namespace {

// read / write may transfer less than asked above this; keep requests within ssize_t.
constexpr std::size_t kMaxChunk = std::size_t{1} << 30U;

int to_fd(NativeHandle handle) noexcept {
    return static_cast<int>(handle);
}

} // namespace

Result<File> File::open(std::string_view path, OpenMode mode) {
    DEGITX_TRY_ASSIGN(const std::string c_path, detail::to_c_path(path));
    int flags = O_CLOEXEC;
    switch (mode) {
    case OpenMode::read:
        flags |= O_RDONLY;
        break;
    case OpenMode::write:
        flags |= O_WRONLY | O_CREAT | O_TRUNC;
        break;
    case OpenMode::append:
        flags |= O_WRONLY | O_CREAT | O_APPEND;
        break;
    case OpenMode::create_new:
        flags |= O_WRONLY | O_CREAT | O_EXCL;
        break;
    }
    const int fd = detail::open_fd(c_path, flags, 0666);
    if (fd < 0) {
        return last_os_error().with_context("opening '{}'", path);
    }
    return File(static_cast<NativeHandle>(fd));
}

// NOLINTNEXTLINE(readability-make-member-function-const): changes the file
Result<std::size_t> File::read(std::span<std::byte> buffer) {
    const std::size_t chunk = std::min(buffer.size(), kMaxChunk);
    const ssize_t count =
        detail::retry_on_eintr([&] { return ::read(to_fd(handle_), buffer.data(), chunk); });
    if (count < 0) {
        return last_os_error();
    }
    return static_cast<std::size_t>(count);
}

// NOLINTNEXTLINE(readability-make-member-function-const): changes the file
Status File::write(std::span<const std::byte> data) {
    while (!data.empty()) {
        const std::size_t chunk = std::min(data.size(), kMaxChunk);
        const ssize_t count =
            detail::retry_on_eintr([&] { return ::write(to_fd(handle_), data.data(), chunk); });
        if (count < 0) {
            return last_os_error();
        }
        data = data.subspan(static_cast<std::size_t>(count));
    }
    return {};
}

// NOLINTNEXTLINE(readability-make-member-function-const): changes the file
Status File::sync() {
#if DEGITX_OS_APPLE
    // fsync only reaches the drive's cache on Apple platforms; F_FULLFSYNC flushes it. Some file
    // systems (network, FAT) do not support it: fall back to fsync there.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    if (detail::retry_on_eintr([&] { return ::fcntl(to_fd(handle_), F_FULLFSYNC); }) == 0) {
        return {};
    }
#endif
    if (detail::retry_on_eintr([&] { return ::fsync(to_fd(handle_)); }) != 0) {
        return last_os_error();
    }
    return {};
}

Result<std::uint64_t> File::size() const {
    struct stat info{};
    if (::fstat(to_fd(handle_), &info) != 0) {
        return last_os_error();
    }
    return static_cast<std::uint64_t>(info.st_size);
}

Status File::close() {
    if (!is_open()) {
        return {};
    }
    const int fd = to_fd(std::exchange(handle_, kInvalidHandle));
    // After EINTR the descriptor is closed on Linux and must not be closed again.
    if (::close(fd) != 0 && errno != EINTR) {
        return last_os_error();
    }
    return {};
}

void File::close_quietly() noexcept {
    if (is_open()) {
        ::close(to_fd(std::exchange(handle_, kInvalidHandle)));
    }
}

Status rename_file(std::string_view from, std::string_view to) {
    DEGITX_TRY_ASSIGN(const std::string c_from, detail::to_c_path(from));
    DEGITX_TRY_ASSIGN(const std::string c_to, detail::to_c_path(to));
    if (::rename(c_from.c_str(), c_to.c_str()) != 0) {
        return last_os_error().with_context("renaming '{}' to '{}'", from, to);
    }
    return {};
}

Status remove_file(std::string_view path) {
    DEGITX_TRY_ASSIGN(const std::string c_path, detail::to_c_path(path));
    if (::unlink(c_path.c_str()) != 0) {
        return last_os_error().with_context("removing '{}'", path);
    }
    return {};
}

Status detail::copy_permissions(std::string_view target, File& file) {
    DEGITX_TRY_ASSIGN(const std::string c_target, to_c_path(target));
    struct stat info{};
    if (::stat(c_target.c_str(), &info) != 0) {
        if (errno == ENOENT) {
            return {}; // a new file: default permissions
        }
        return last_os_error().with_context("reading the permissions of '{}'", target);
    }
    if (::fchmod(to_fd(file.native_handle()), info.st_mode & 07777U) != 0) {
        return last_os_error().with_context("copying the permissions of '{}'", target);
    }
    return {};
}

Status detail::sync_parent_directory(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    std::string_view directory = ".";
    if (slash == 0) {
        directory = "/";
    } else if (slash != std::string_view::npos) {
        directory = path.substr(0, slash);
    }
    DEGITX_TRY_ASSIGN(const std::string c_directory, to_c_path(directory));
    const int fd = open_fd(c_directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return last_os_error().with_context("opening directory '{}'", directory);
    }
    Status status;
    // Some file systems cannot sync a directory (EINVAL); the rename is then as durable as it gets.
    if (::fsync(fd) != 0 && errno != EINVAL) {
        status = last_os_error().with_context("syncing directory '{}'", directory);
    }
    ::close(fd);
    return status;
}

Result<MappedFile> MappedFile::open(std::string_view path) {
    DEGITX_TRY_ASSIGN(const std::string c_path, detail::to_c_path(path));
    const int fd = detail::open_fd(c_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return last_os_error().with_context("opening '{}'", path);
    }
    struct stat info{};
    if (::fstat(fd, &info) != 0) {
        Error error = last_os_error().with_context("mapping '{}'", path);
        ::close(fd);
        return error;
    }
    if (info.st_size == 0) {
        ::close(fd);
        return MappedFile{}; // mmap rejects a zero length
    }
    if (!std::in_range<std::size_t>(info.st_size)) {
        ::close(fd); // 32-bit targets: the file does not fit into the address space
        return Error{Errc::limit_exceeded,
                     std::format("mapping '{}': the file is larger than the address space", path)};
    }
    const auto size = static_cast<std::size_t>(info.st_size);
    const void* view = ::mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    // The mapping keeps the file alive; the descriptor is not needed any more.
    Error error = last_os_error();
    ::close(fd);
    if (view == MAP_FAILED) {
        return std::move(error).with_context("mapping '{}'", path);
    }
    return MappedFile(static_cast<const std::byte*>(view), size);
}

void MappedFile::unmap() noexcept {
    if (data_ != nullptr) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): munmap takes void*
        ::munmap(const_cast<std::byte*>(data_), size_);
        data_ = nullptr;
        size_ = 0;
    }
}

} // namespace degitx::sys
