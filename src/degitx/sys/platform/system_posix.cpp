#include <degitx/sys/environment.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/process.hpp>

#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace degitx::sys {

Error last_os_error() noexcept {
    return Error::from_errno(errno);
}

std::optional<std::string> get_env(std::string_view name) {
    if (name.empty() || name.find('=') != std::string_view::npos ||
        name.find('\0') != std::string_view::npos) {
        return std::nullopt;
    }
    const std::string c_name(name);
    // The library never modifies the environment (see environment.hpp).
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    const char* value = std::getenv(c_name.c_str());
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string(value);
}

std::uint64_t process_id() noexcept {
    return static_cast<std::uint64_t>(::getpid());
}

Result<std::string> host_name() {
    std::array<char, 256> name{}; // POSIX allows 255 bytes; Linux gives at most 64
    if (::gethostname(name.data(), name.size() - 1) != 0) {
        return last_os_error().with_context("gethostname");
    }
    return std::string(name.data());
}

} // namespace degitx::sys
