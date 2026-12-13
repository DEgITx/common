// macOS and iOS.

#include <degitx/core/utf8.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/process.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/sys/thread.hpp>

#include <mach-o/dyld.h>
#include <pthread.h>
#include <sys/param.h> // PATH_MAX

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

namespace degitx::sys {

void secure_random(std::span<std::byte> out) {
    // Never fails; it blocks only until the kernel pool is seeded at boot.
    ::arc4random_buf(out.data(), out.size());
}

Result<std::string> executable_path() {
    std::uint32_t size = 0;
    ::_NSGetExecutablePath(nullptr, &size); // asks for the size
    std::string path(size, '\0');
    if (::_NSGetExecutablePath(path.data(), &size) != 0) {
        return Error{Errc::internal, "_NSGetExecutablePath failed"};
    }
    std::string resolved(PATH_MAX, '\0');
    if (::realpath(path.c_str(), resolved.data()) == nullptr) {
        return last_os_error().with_context("resolving '{}'", path.c_str());
    }
    resolved.resize(std::string_view(resolved.c_str()).size());
    return resolved;
}

void set_current_thread_name(std::string_view name) {
    const std::string truncated(utf8_truncate(name.substr(0, name.find('\0')), 63));
    ::pthread_setname_np(truncated.c_str());
}

std::uint64_t current_thread_id() noexcept {
    std::uint64_t id = 0;
    ::pthread_threadid_np(nullptr, &id);
    return id;
}

} // namespace degitx::sys
