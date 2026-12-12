#include <degitx/core/version.hpp>

namespace degitx {

Version library_version() noexcept {
    return kVersion;
}

std::string_view library_version_string() noexcept {
    return DEGITX_VERSION_STRING;
}

} // namespace degitx
