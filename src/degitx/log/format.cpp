#include <degitx/core/time.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/log/sink.hpp>

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::log {
namespace {

constexpr std::string_view kHexDigits = "0123456789abcdef";

// Bytes that are copied as they are: printable ASCII. Everything else takes the slow path.
[[nodiscard]] constexpr bool is_plain(unsigned char byte) noexcept {
    return byte >= 0x20 && byte < 0x7F;
}

void append_padded(std::string& out, unsigned value, std::size_t width) {
    std::array<char, 10> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), value);
    static_cast<void>(error); // 10 digits always fit an unsigned
    const auto count = static_cast<std::size_t>(end - digits.data());
    if (count < width) {
        out.append(width - count, '0');
    }
    out.append(digits.data(), count);
}

[[nodiscard]] std::string_view level_color(Level level) noexcept {
    switch (level) {
    case Level::trace:
        return "\x1b[90m"; // bright black (gray)
    case Level::debug:
        return "\x1b[36m"; // cyan
    case Level::info:
        return "\x1b[32m"; // green
    case Level::warn:
        return "\x1b[33m"; // yellow
    case Level::error:
        return "\x1b[1;31m"; // bold red
    case Level::off:
        break;
    }
    return {};
}

constexpr std::string_view kDim = "\x1b[2m";
constexpr std::string_view kReset = "\x1b[0m";

// The file name without directories (either separator, as __FILE__ may use both on Windows).
[[nodiscard]] std::string_view base_name(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

} // namespace

std::string_view level_label(Level level) noexcept {
    switch (level) {
    case Level::trace:
        return "TRACE";
    case Level::debug:
        return "DEBUG";
    case Level::info:
        return "INFO";
    case Level::warn:
        return "WARN";
    case Level::error:
        return "ERROR";
    case Level::off:
        return "OFF";
    }
    return "?";
}

void append_timestamp(std::string& out, UtcTime time) {
    const UtcDateTime date = to_date_time(time);
    // Years outside 0..9999 cannot appear in log records from a sane clock; print them anyway.
    if (date.year < 0 || date.year > 9999) {
        out += std::to_string(date.year);
    } else {
        append_padded(out, static_cast<unsigned>(date.year), 4);
    }
    out += '-';
    append_padded(out, date.month, 2);
    out += '-';
    append_padded(out, date.day, 2);
    out += 'T';
    append_padded(out, date.hour, 2);
    out += ':';
    append_padded(out, date.minute, 2);
    out += ':';
    append_padded(out, date.second, 2);
    out += '.';
    append_padded(out, date.microsecond / 1000, 3);
    out += 'Z';
}

void append_escaped(std::string& out, std::string_view message) {
    std::size_t position = 0;
    while (position < message.size()) {
        // Copy the longest run of printable ASCII at once: the common case.
        std::size_t run = position;
        while (run < message.size() && is_plain(static_cast<unsigned char>(message[run]))) {
            ++run;
        }
        out.append(message, position, run - position);
        position = run;
        if (position == message.size()) {
            break;
        }

        const auto byte = static_cast<unsigned char>(message[position]);
        if (byte < 0x80) { // a C0 control or DEL
            switch (byte) {
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                out += "\\x";
                out += kHexDigits[byte >> 4U];
                out += kHexDigits[byte & 0xFU];
                break;
            }
            ++position;
            continue;
        }

        const Utf8Decoded decoded = utf8_decode(message.substr(position));
        if (!decoded.valid) {
            utf8_append(out, kReplacementCharacter);
        } else if (decoded.code_point <= 0x9F) {
            // C1 controls (U+0080..U+009F): some terminals act on them like ESC sequences.
            out += "\\u{";
            out += kHexDigits[(decoded.code_point >> 4U) & 0xFU];
            out += kHexDigits[decoded.code_point & 0xFU];
            out += '}';
        } else {
            out.append(message, position, decoded.size);
        }
        position += decoded.size;
    }
}

void append_line(std::string& out, const Record& record, const LineFormat& format) {
    if (format.time) {
        if (format.color) {
            out += kDim;
        }
        append_timestamp(out, record.time);
        if (format.color) {
            out += kReset;
        }
        out += ' ';
    }
    if (format.level) {
        const std::string_view label = level_label(record.level);
        if (format.color) {
            out += level_color(record.level);
        }
        out += label;
        if (format.color) {
            out += kReset;
        }
        out.append(label.size() < 5 ? 5 - label.size() + 1 : 1, ' ');
    }
    if (format.thread) {
        out += '[';
        out += std::to_string(record.thread_id);
        out += "] ";
    }
    if (record.category != nullptr) {
        out += record.category->name();
        out += ": ";
    }
    append_escaped(out, record.message);
    if (format.source && !record.file.empty()) {
        out += " (";
        append_escaped(out, base_name(record.file));
        out += ':';
        out += std::to_string(record.line);
        out += ')';
    }
    out += '\n';
}

} // namespace degitx::log
