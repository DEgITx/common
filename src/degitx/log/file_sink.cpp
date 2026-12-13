#include <degitx/log/sinks.hpp>
#include <degitx/sys/file.hpp>

#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <string>
#include <utility>

namespace degitx::log {
namespace {

// Output is written when a batch ends, or earlier once this much is buffered.
constexpr std::size_t kWriteThreshold = std::size_t{64} * 1024;

// After a failed rotation, how much more the file grows before the next attempt.
constexpr std::uint64_t kMinRotationRetry = std::uint64_t{64} * 1024;

class FileSink final : public Sink {
public:
    FileSink(std::string path, const FileOptions& options, sys::File file, std::uint64_t size)
        : path_(std::move(path)), options_(options), file_(std::move(file)), size_(size) {
        options_.format.color = false;
    }

    // Rotates now; false if the current file had to be kept.
    bool rotate() noexcept {
        static_cast<void>(file_.close()); // errors of a log file being closed help no one
        bool rotated = true;
        if (options_.max_files == 0) {
            rotated = open(sys::OpenMode::write); // truncate
        } else {
            // path.(N-1) -> path.N, ..., path -> path.1. rename_file replaces the target, so the
            // oldest file disappears in the first step. Gaps (missing files) are skipped.
            for (std::uint32_t index = options_.max_files - 1; index >= 1; --index) {
                static_cast<void>(sys::rename_file(numbered(index), numbered(index + 1)));
            }
            rotated = sys::rename_file(path_, numbered(1)).has_value();
            rotated = open(sys::OpenMode::append) && rotated;
        }
        retry_size_ = rotated ? 0 : size_ + std::max(options_.max_size / 8, kMinRotationRetry);
        return rotated;
    }

    // NOLINTNEXTLINE(bugprone-exception-escape): allocation failure terminates (§6.3)
    void write(const Record& record) noexcept override {
        const std::size_t before = buffer_.size();
        append_line(buffer_, record, options_.format);
        const std::uint64_t line = buffer_.size() - before;
        if (options_.max_size != 0 && size_ + before > 0 &&
            size_ + before + line > std::max(options_.max_size, retry_size_)) {
            // Everything before this line belongs in the current file.
            write_out(std::string_view(buffer_).substr(0, before));
            buffer_.erase(0, before);
            rotate();
        }
        if (buffer_.size() >= kWriteThreshold) {
            flush();
        }
    }

    // Allocation failure terminates (ARCHITECTURE §6.3); nothing else here throws.
    // NOLINTNEXTLINE(bugprone-exception-escape)
    void flush() noexcept override {
        if (!file_.is_open() && !buffer_.empty()) {
            static_cast<void>(open(sys::OpenMode::append)); // after a failed reopen
        }
        write_out(buffer_);
        buffer_.clear();
        if (buffer_.capacity() > 4 * kWriteThreshold) {
            buffer_.shrink_to_fit();
        }
    }

private:
    [[nodiscard]] std::string numbered(std::uint32_t index) const {
        return std::format("{}.{}", path_, index);
    }

    // Reopens path_; on failure output is dropped until a later flush reopens it.
    bool open(sys::OpenMode mode) noexcept {
        Result<sys::File> file = sys::File::open(path_, mode);
        if (!file) {
            size_ = 0;
            return false;
        }
        file_ = std::move(*file);
        size_ = file_.size().value_or(0);
        return true;
    }

    void write_out(std::string_view text) noexcept {
        if (text.empty() || !file_.is_open()) {
            return;
        }
        // A failed write (disk full) loses this text; the next batch tries again.
        if (file_.write(text)) {
            size_ += text.size();
        }
    }

    std::string path_;
    FileOptions options_;
    sys::File file_;
    std::uint64_t size_ = 0;
    std::uint64_t retry_size_ = 0; // non-zero after a failed rotation
    std::string buffer_;
};

} // namespace

Result<std::shared_ptr<Sink>> file_sink(std::string_view path, const FileOptions& options) {
    // The errors name the path already.
    DEGITX_TRY_ASSIGN(sys::File file, sys::File::open(path, sys::OpenMode::append));
    DEGITX_TRY_ASSIGN(const std::uint64_t size, file.size());
    auto sink = std::make_shared<FileSink>(std::string(path), options, std::move(file), size);
    if (options.rotate_on_open && size != 0) {
        sink->rotate();
    }
    return std::shared_ptr<Sink>(std::move(sink));
}

} // namespace degitx::log
