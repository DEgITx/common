#include <degitx/core/parse.hpp>
#include <degitx/core/strings.hpp>
#include <degitx/log/platform/console_platform.hpp>
#include <degitx/sys/environment.hpp>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <optional>
#include <string>

namespace degitx::log::detail {
namespace {

// systemd sets JOURNAL_STREAM="<device>:<inode>" for services whose stdout or stderr is the
// journal; children that inherit the variable but not the stream must not use the journal
// format, hence the comparison with the descriptor itself.
[[nodiscard]] bool is_journal(int fd) {
    const std::optional<std::string> value = sys::get_env("JOURNAL_STREAM");
    if (!value) {
        return false;
    }
    const auto parts = split_once(*value, ':');
    if (!parts) {
        return false;
    }
    const Result<std::uint64_t> device = parse_int<std::uint64_t>(parts->first);
    const Result<std::uint64_t> inode = parse_int<std::uint64_t>(parts->second);
    struct stat info{};
    if (!device || !inode || ::fstat(fd, &info) != 0) {
        return false;
    }
    return static_cast<std::uint64_t>(info.st_dev) == *device &&
           static_cast<std::uint64_t>(info.st_ino) == *inode;
}

} // namespace

ConsoleTarget open_console(ConsoleStream stream) noexcept {
    ConsoleTarget target;
    const int fd = stream == ConsoleStream::standard_output ? STDOUT_FILENO : STDERR_FILENO;
    if (::fcntl(fd, F_GETFD) == -1) { // NOLINT(cppcoreguidelines-pro-type-vararg)
        return target;                // closed
    }
    target.handle = static_cast<std::uintptr_t>(fd);
    target.valid = true;
    if (::isatty(fd) == 1) {
        const std::optional<std::string> term = sys::get_env("TERM");
        target.terminal = !term || *term != "dumb";
    } else {
        target.journal = is_journal(fd);
    }
    return target;
}

void write_console(const ConsoleTarget& target, std::string_view text) noexcept {
    if (!target.valid) {
        return;
    }
    const auto fd = static_cast<int>(target.handle);
    while (!text.empty()) {
        const ssize_t written = ::write(fd, text.data(), text.size());
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        if (written == 0) {
            return;
        }
        text.remove_prefix(static_cast<std::size_t>(written));
    }
}

} // namespace degitx::log::detail
