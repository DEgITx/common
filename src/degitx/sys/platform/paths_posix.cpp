// Linux, Android, macOS and iOS.

#include <degitx/core/platform.hpp>
#include <degitx/sys/environment.hpp>
#include <degitx/sys/paths.hpp>
#include <degitx/sys/platform/paths_platform.hpp>

#include <pwd.h>
#include <unistd.h>

#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace degitx::sys {
namespace {

std::optional<std::string> non_empty_env(std::string_view name) {
    std::optional<std::string> value = get_env(name);
    if (value && value->empty()) {
        return std::nullopt;
    }
    return value;
}

[[maybe_unused]] Result<std::string> home_dir() {
    if (std::optional<std::string> home = non_empty_env("HOME")) {
        return *std::move(home);
    }
    std::array<char, 4096> buffer{};
    passwd entry{};
    passwd* found = nullptr; // NOLINT(misc-const-correctness): getpwuid_r takes passwd**
    if (::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) == 0 &&
        found != nullptr && found->pw_dir != nullptr && found->pw_dir[0] != '\0') {
        return std::string(found->pw_dir);
    }
    return Error{Errc::not_found, "the home directory is unknown: HOME is not set"};
}

std::string without_trailing_slash(std::string path) {
    while (path.size() > 1 && path.back() == '/') {
        path.pop_back();
    }
    return path;
}

#if !DEGITX_OS_APPLE && !DEGITX_OS_ANDROID
// An XDG base directory: the variable when it holds an absolute path, else $HOME/<fallback>.
Result<std::string> xdg_dir(std::string_view variable, std::string_view fallback) {
    if (std::optional<std::string> value = non_empty_env(variable);
        value && value->front() == '/') {
        return without_trailing_slash(*std::move(value));
    }
    DEGITX_TRY_ASSIGN(const std::string home, home_dir());
    return std::format("{}/{}", without_trailing_slash(home), fallback);
}
#endif

} // namespace

Result<std::string> app_dir(AppDir dir, std::string_view app) {
    DEGITX_TRY(detail::check_app_name(app));
#if DEGITX_OS_ANDROID
    static_cast<void>(dir);
    return Error{Errc::unsupported, "Android apps take their directories from Context "
                                    "(getFilesDir, getCacheDir) and pass them down"};
#elif DEGITX_OS_APPLE
    DEGITX_TRY_ASSIGN(std::string home, home_dir());
    home = without_trailing_slash(std::move(home));
    switch (dir) {
    case AppDir::cache:
        return std::format("{}/Library/Caches/{}", home, app);
    case AppDir::logs:
        return std::format("{}/Library/Logs/{}", home, app);
    default:
        return std::format("{}/Library/Application Support/{}", home, app);
    }
#else
    // A systemd unit with ConfigurationDirectory= and friends names the directories itself.
    static constexpr std::array<std::string_view, 4> kSystemd = {
        "CONFIGURATION_DIRECTORY", "STATE_DIRECTORY", "CACHE_DIRECTORY", "LOGS_DIRECTORY"};
    if (std::optional<std::string> value =
            non_empty_env(kSystemd.at(static_cast<std::size_t>(dir)))) {
        return without_trailing_slash(value->substr(0, value->find(':')));
    }
    switch (dir) {
    case AppDir::config: {
        DEGITX_TRY_ASSIGN(const std::string base, xdg_dir("XDG_CONFIG_HOME", ".config"));
        return std::format("{}/{}", base, app);
    }
    case AppDir::data: {
        DEGITX_TRY_ASSIGN(const std::string base, xdg_dir("XDG_DATA_HOME", ".local/share"));
        return std::format("{}/{}", base, app);
    }
    case AppDir::cache: {
        DEGITX_TRY_ASSIGN(const std::string base, xdg_dir("XDG_CACHE_HOME", ".cache"));
        return std::format("{}/{}", base, app);
    }
    case AppDir::logs:
        break;
    }
    DEGITX_TRY_ASSIGN(const std::string base, xdg_dir("XDG_STATE_HOME", ".local/state"));
    return std::format("{}/{}/logs", base, app);
#endif
}

Result<std::string> temp_dir() {
    if (std::optional<std::string> value = non_empty_env("TMPDIR")) {
        return without_trailing_slash(*std::move(value));
    }
#if DEGITX_OS_ANDROID
    return Error{Errc::unsupported, "TMPDIR is not set; Android apps use Context.getCacheDir()"};
#elif DEGITX_OS_APPLE
    std::array<char, 1024> buffer{};
    const std::size_t size = ::confstr(_CS_DARWIN_USER_TEMP_DIR, buffer.data(), buffer.size());
    if (size > 0 && size <= buffer.size()) {
        return without_trailing_slash(std::string(buffer.data()));
    }
    return std::string("/tmp");
#else
    return std::string("/tmp");
#endif
}

} // namespace degitx::sys
