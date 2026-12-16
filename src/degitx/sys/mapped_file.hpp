#pragma once

// A read-only memory mapping of a whole file.
//
//   DEGITX_TRY_ASSIGN(sys::MappedFile file, sys::MappedFile::open("feeds.db"));
//   std::string_view text = file.text();
//
// Pages are loaded lazily by the OS and shared with other processes mapping the same file.
// An empty file gives a valid, empty mapping. The file handle is closed right after mapping;
// on Windows it is opened with all sharing modes, so the file can still be renamed or deleted.
// If another process truncates the file while it is mapped, reading the lost pages crashes the
// process (SIGBUS / EXCEPTION_IN_PAGE_ERROR): map only files that are replaced, not rewritten in
// place. A file larger than the address space (past 4 GiB on 32-bit targets) gives
// Errc::limit_exceeded; in practice a 32-bit process rarely finds 2 GiB of free address space, so
// the mapping itself may fail earlier with the OS error. Thread-safety: the bytes may be read from
// any thread; the object is not synchronized.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstddef>
#include <span>
#include <string_view>
#include <utility>

namespace degitx::sys {

class MappedFile {
public:
    // Paths as in file.hpp.
    [[nodiscard]] DEGITX_API static Result<MappedFile> open(std::string_view path);

    MappedFile() noexcept = default;
    MappedFile(MappedFile&& other) noexcept
        : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}
    MappedFile& operator=(MappedFile&& other) noexcept {
        if (this != &other) {
            unmap();
            data_ = std::exchange(other.data_, nullptr);
            size_ = std::exchange(other.size_, 0);
        }
        return *this;
    }
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    ~MappedFile() { unmap(); }

    [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return {data_, size_}; }
    [[nodiscard]] std::string_view text() const noexcept {
        return {reinterpret_cast<const char*>(data_), size_};
    }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

private:
    MappedFile(const std::byte* data, std::size_t size) noexcept : data_(data), size_(size) {}
    DEGITX_API void unmap() noexcept;

    const std::byte* data_ = nullptr;
    std::size_t size_ = 0;
};

} // namespace degitx::sys
