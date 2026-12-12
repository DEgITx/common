#include <degitx/core/platform/error_platform.hpp>

namespace degitx::detail {

Errc platform_errc_from_win32(std::uint32_t /*error*/) noexcept {
    return Errc::unknown;
}

std::string platform_win32_message(std::uint32_t /*error*/) {
    return {};
}

} // namespace degitx::detail
