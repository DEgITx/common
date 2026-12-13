// Linux and Android.

#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/platform/posix.hpp>
#include <degitx/sys/process.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/sys/thread.hpp>

#include <pthread.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace degitx::sys {
namespace {

// For kernels before 3.17, which lack getrandom.
void read_urandom(std::span<std::byte> out) {
    Result<File> file = File::open("/dev/urandom", OpenMode::read);
    DEGITX_CHECK_MSG(file.has_value(), "no source of randomness: {}",
                     file ? "" : file.error().message());
    while (!out.empty()) {
        Result<std::size_t> count = file->read(out);
        DEGITX_CHECK_MSG(count.has_value() && *count > 0, "reading /dev/urandom failed");
        out = out.subspan(*count);
    }
}

} // namespace

void secure_random(std::span<std::byte> out) {
#ifdef SYS_getrandom
    while (!out.empty()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): syscall is variadic
        const long count = ::syscall(SYS_getrandom, out.data(), out.size(), 0);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == ENOSYS || errno == EPERM) { // old kernel, or a seccomp filter
                read_urandom(out);
                return;
            }
            DEGITX_CHECK_MSG(false, "getrandom failed: {}", last_os_error().message());
        }
        out = out.subspan(static_cast<std::size_t>(count));
    }
#else
    read_urandom(out);
#endif
}

Result<std::string> executable_path() {
    std::string path(256, '\0');
    for (;;) {
        const ssize_t length = ::readlink("/proc/self/exe", path.data(), path.size());
        if (length < 0) {
            return last_os_error().with_context("reading /proc/self/exe");
        }
        if (static_cast<std::size_t>(length) < path.size()) { // otherwise possibly truncated
            path.resize(static_cast<std::size_t>(length));
            return path;
        }
        path.resize(path.size() * 2);
    }
}

void set_current_thread_name(std::string_view name) {
    // The kernel keeps 16 bytes including the terminator.
    const std::string truncated(utf8_truncate(name.substr(0, name.find('\0')), 15));
    ::pthread_setname_np(::pthread_self(), truncated.c_str());
}

std::uint64_t current_thread_id() noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg)
    return static_cast<std::uint64_t>(::syscall(SYS_gettid));
}

} // namespace degitx::sys
