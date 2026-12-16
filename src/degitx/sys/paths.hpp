#pragma once

// Standard per-user directories for an application's files.
//
//   DEGITX_TRY_ASSIGN(std::string dir, sys::app_dir(sys::AppDir::config, "dxdaemon"));
//   DEGITX_TRY(sys::create_directories(dir));
//
//              Windows                       Linux (XDG)                 macOS / iOS
//   config     %APPDATA%\<app>               ~/.config/<app>             ~/Library/Application
//   Support/<app> data       %LOCALAPPDATA%\<app>          ~/.local/share/<app>
//   ~/Library/Application Support/<app> cache      %LOCALAPPDATA%\<app>\cache    ~/.cache/<app>
//   ~/Library/Caches/<app> logs       %LOCALAPPDATA%\<app>\logs     ~/.local/state/<app>/logs
//   ~/Library/Logs/<app>
//
// - Windows: the known folders (SHGetKnownFolderPath), which also work for service accounts.
// - Linux: $XDG_CONFIG_HOME, $XDG_DATA_HOME, $XDG_CACHE_HOME, $XDG_STATE_HOME when set and
//   absolute, otherwise under $HOME (or the passwd entry). Under systemd, the unit's
//   $CONFIGURATION_DIRECTORY, $STATE_DIRECTORY, $CACHE_DIRECTORY and $LOGS_DIRECTORY win (their
//   first entry, as is: they already name the application's directory); data uses
//   $STATE_DIRECTORY.
// - iOS: the same as macOS inside the app's sandbox ($HOME is the container).
// - Android: Errc::unsupported. Native code cannot see the app's directories; take them from
//   Context.getFilesDir() / getCacheDir() and pass them down.
//
// The directories may not exist yet: create them with create_directories (file.hpp). Paths are
// UTF-8 and absolute, without a trailing separator. `app` must be a non-empty single path
// component (no separators, not "." or ".."): Errc::invalid_argument otherwise.
// Thread-safety: safe as long as nothing modifies the environment.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::sys {

enum class AppDir : std::uint8_t {
    config, // settings the user may edit
    data,   // state and databases that must survive
    cache,  // anything that can be rebuilt
    logs
};

[[nodiscard]] DEGITX_API Result<std::string> app_dir(AppDir dir, std::string_view app);

// The directory for temporary files: GetTempPath2W on Windows, $TMPDIR or /tmp on Linux,
// the per-user temporary directory on Apple ($TMPDIR, confstr). On Android: $TMPDIR, else
// Errc::unsupported (apps use Context.getCacheDir()).
[[nodiscard]] DEGITX_API Result<std::string> temp_dir();

} // namespace degitx::sys
