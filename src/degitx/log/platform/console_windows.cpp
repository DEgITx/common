#include <degitx/core/utf16.hpp>
#include <degitx/log/platform/console_platform.hpp>

#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <string>

namespace degitx::log::detail {

ConsoleTarget open_console(ConsoleStream stream) noexcept {
    ConsoleTarget target;
    void* const handle = GetStdHandle(stream == ConsoleStream::standard_output ? STD_OUTPUT_HANDLE
                                                                               : STD_ERROR_HANDLE);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE) {
        return target;
    }
    target.handle = reinterpret_cast<std::uintptr_t>(handle);
    target.valid = true;
    DWORD mode = 0;
    if (GetConsoleMode(handle, &mode) != 0) {
        target.wide_console = true;
        // Windows 10 1607+ consoles interpret ANSI sequences once asked to.
        target.terminal = (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0 ||
                          SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
    }
    return target;
}

void write_console(const ConsoleTarget& target, std::string_view text) noexcept {
    if (!target.valid || text.empty()) {
        return;
    }
    auto* const handle =
        reinterpret_cast<HANDLE>(target.handle); // NOLINT(performance-no-int-to-ptr)
    if (!target.wide_console) {
        // A file or a pipe: the UTF-8 bytes as they are.
        while (!text.empty()) {
            DWORD written = 0;
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(text.size(), 1U << 30U));
            if (WriteFile(handle, text.data(), chunk, &written, nullptr) == 0 || written == 0) {
                return;
            }
            text.remove_prefix(written);
        }
        return;
    }
    // A console shows UTF-8 bytes correctly only under code page 65001; UTF-16 always works.
    const Result<std::u16string> wide = utf8_to_utf16(text);
    if (!wide) {
        return;
    }
    std::u16string_view rest = *wide;
    while (!rest.empty()) {
        // Bounded chunks (old consoles reject huge writes), never splitting a surrogate pair.
        std::size_t count = std::min<std::size_t>(rest.size(), 16384);
        if (count < rest.size() && rest[count - 1] >= 0xD800 && rest[count - 1] <= 0xDBFF) {
            --count;
        }
        DWORD written = 0;
        if (WriteConsoleW(handle, rest.data(), static_cast<DWORD>(count), &written, nullptr) == 0 ||
            written == 0) {
            return;
        }
        rest.remove_prefix(written);
    }
}

} // namespace degitx::log::detail
