#pragma once

#include <degitx/config.hpp>
#include <degitx/core/export.hpp>

#include <compare>
#include <string_view>

namespace degitx {

struct Version {
    int major = 0;
    int minor = 0;
    int patch = 0;

    friend constexpr auto operator<=>(const Version&, const Version&) = default;
};

// Version of the headers this translation unit was compiled against.
inline constexpr Version kVersion{
    .major = DEGITX_VERSION_MAJOR,
    .minor = DEGITX_VERSION_MINOR,
    .patch = DEGITX_VERSION_PATCH,
};

// Version of the compiled library. Differs from kVersion only when headers and the linked
// library come from different builds, which is a packaging error worth detecting at startup.
[[nodiscard]] DEGITX_API Version library_version() noexcept;

// "MAJOR.MINOR.PATCH" of the compiled library.
[[nodiscard]] DEGITX_API std::string_view library_version_string() noexcept;

} // namespace degitx
