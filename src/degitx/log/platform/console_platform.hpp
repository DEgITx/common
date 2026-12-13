#pragma once

// The OS side of the console sink. Private to degitx::log.

#include <degitx/log/sinks.hpp>

#include <cstdint>
#include <string_view>

namespace degitx::log::detail {

struct ConsoleTarget {
    std::uintptr_t handle = 0; // file descriptor or HANDLE
    bool valid = false;        // false when the stream is closed: writes are skipped
    bool terminal = false;     // an interactive terminal that understands ANSI colors
    bool journal = false;      // connected to the systemd journal (JOURNAL_STREAM)
    bool wide_console = false; // Windows console: written as UTF-16 with WriteConsoleW
};

// Inspects stdout or stderr; on a Windows console also enables ANSI escape processing.
[[nodiscard]] ConsoleTarget open_console(ConsoleStream stream) noexcept;

// Writes all of `text` (valid UTF-8), ignoring errors.
void write_console(const ConsoleTarget& target, std::string_view text) noexcept;

} // namespace degitx::log::detail
