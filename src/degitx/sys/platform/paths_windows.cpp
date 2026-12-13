#include <degitx/core/utf16.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/paths.hpp>
#include <degitx/sys/platform/paths_platform.hpp>
#include <degitx/sys/platform/windows.hpp>

#include <knownfolders.h>
#include <shlobj.h>

#include <format>
#include <string>
#include <string_view>

namespace degitx::sys {
namespace {

Result<std::string> known_folder(const KNOWNFOLDERID& id, std::string_view what) {
    PWSTR path = nullptr;
    const HRESULT result = ::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path);
    if (FAILED(result)) {
        ::CoTaskMemFree(path);
        return Error::from_win32(static_cast<std::uint32_t>(HRESULT_CODE(result)))
            .with_context("finding the {} folder", what);
    }
    const std::u16string_view wide(reinterpret_cast<const char16_t*>(path));
    Result<std::string> utf8 = utf16_to_utf8(wide);
    ::CoTaskMemFree(path);
    return utf8;
}

} // namespace

Result<std::string> app_dir(AppDir dir, std::string_view app) {
    DEGITX_TRY(detail::check_app_name(app));
    if (dir == AppDir::config) {
        DEGITX_TRY_ASSIGN(std::string base, known_folder(FOLDERID_RoamingAppData, "AppData"));
        return std::format("{}\\{}", base, app);
    }
    DEGITX_TRY_ASSIGN(std::string base, known_folder(FOLDERID_LocalAppData, "LocalAppData"));
    switch (dir) {
    case AppDir::cache:
        return std::format("{}\\{}\\cache", base, app);
    case AppDir::logs:
        return std::format("{}\\{}\\logs", base, app);
    default:
        return std::format("{}\\{}", base, app);
    }
}

Result<std::string> temp_dir() {
    std::u16string path(MAX_PATH + 1, u'\0');
    const DWORD length = ::GetTempPathW(static_cast<DWORD>(path.size()), detail::wide_ptr(path));
    if (length == 0 || length >= path.size()) {
        return last_os_error().with_context("GetTempPathW");
    }
    path.resize(length);
    while (path.size() > 3 && (path.back() == u'\\' || path.back() == u'/')) { // keep "C:\"
        path.pop_back();
    }
    return utf16_to_utf8(path);
}

} // namespace degitx::sys
