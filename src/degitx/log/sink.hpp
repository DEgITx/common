#pragma once

// Records and sinks: the output half of degitx::log.
//
// A log statement formats its message once into a Record; the logger hands that record to every
// sink (see logger.hpp), and each sink lays it out for its destination. append_line() is the
// standard one-line layout that the console and file sinks use, and custom sinks may reuse:
//
//   2026-12-13T10:15:30.123Z INFO  [18244] net: connected to 192.0.2.1:443
//
// Messages are untrusted text (they often quote network input), so the layout escapes them:
// control characters become "\n", "\r", "\t"-style or "\xNN" escapes, C1 controls "\u{NN}", and
// invalid UTF-8 becomes U+FFFD. A record therefore always takes exactly one line, and a message
// cannot forge other records or send escape sequences to a terminal.

#include <degitx/core/export.hpp>
#include <degitx/core/time.hpp>
#include <degitx/log/category.hpp>

#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::log {

// One log statement. Its views are valid only during the Sink::write call; a sink that keeps
// data must copy it.
struct Record {
    Level level = Level::info;
    const Category* category = nullptr; // never null for records from the logger
    UtcTime time;                       // when the statement ran
    std::uint64_t thread_id = 0;        // sys::current_thread_id() of the logging thread
    std::string_view message;           // formatted, raw (unescaped) UTF-8 or arbitrary bytes
    std::string_view file;              // __FILE__ of the statement, as the compiler spelled it
    std::uint32_t line = 0;
};

// A destination for records. The logger calls a sink from one thread at a time (never
// concurrently), so implementations need no locking of their own; a sink is shared with the
// logger through std::shared_ptr and lives until the logger drops it and the caller lets go.
//
// A sink must not log (such records are dropped and counted, see dropped_records()) or change
// the logger's sinks, and must not throw.
class Sink {
public:
    Sink() = default;
    Sink(const Sink&) = delete;
    Sink& operator=(const Sink&) = delete;
    Sink(Sink&&) = delete;
    Sink& operator=(Sink&&) = delete;
    virtual ~Sink() = default;

    // Consumes one record. May buffer: flush() follows every delivery batch (every record in
    // synchronous mode), so buffered output is never left behind for long.
    virtual void write(const Record& record) noexcept = 0;

    // Hands buffered output to the OS. Called after each delivery batch and by log::flush().
    virtual void flush() noexcept {}
};

// Which fields append_line() writes.
struct LineFormat {
    bool time = true;    // "2026-12-13T10:15:30.123Z " (UTC, milliseconds)
    bool level = true;   // "INFO  " (padded to 5 characters)
    bool thread = true;  // "[18244] "
    bool source = false; // " (file.cpp:42)" after the message (file name without directories)
    bool color = false;  // ANSI colors for the level (and dimmed time) on terminals
};

// Appends one record as a line: [time] [level] [thread] category: message [source] "\n".
DEGITX_API void append_line(std::string& out, const Record& record, const LineFormat& format = {});

// Appends `message` escaped as described at the top of this file (no newline).
DEGITX_API void append_escaped(std::string& out, std::string_view message);

// Appends "YYYY-MM-DDTHH:MM:SS.mmmZ" (24 characters).
DEGITX_API void append_timestamp(std::string& out, UtcTime time);

// "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "OFF".
[[nodiscard]] DEGITX_API std::string_view level_label(Level level) noexcept;

} // namespace degitx::log
