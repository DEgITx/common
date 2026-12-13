#pragma once

// A uniquely named directory under the current directory, removed with its contents at scope
// exit. The current directory rather than the system temp directory: Android test binaries run
// from /data/local/tmp, where TMPDIR is usually not set.

#include <degitx/sys/random.hpp>

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>

namespace degitx::test {

class TempDir {
public:
    TempDir() {
        std::error_code error;
        path_ = std::filesystem::current_path(error) /
                std::format("degitx_test_{:016x}", sys::secure_random_u64());
        std::filesystem::create_directory(path_, error);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

    // The UTF-8 path of `name` inside the directory.
    [[nodiscard]] std::string file(std::string_view name) const {
        const std::u8string utf8 =
            (path_ / std::filesystem::path(std::u8string(name.begin(), name.end()))).u8string();
        return {utf8.begin(), utf8.end()};
    }

    // The names in the directory.
    [[nodiscard]] std::size_t count() const {
        std::error_code error;
        std::size_t n = 0;
        for (auto it = std::filesystem::directory_iterator(path_, error);
             it != std::filesystem::directory_iterator(); it.increment(error)) {
            ++n;
        }
        return n;
    }

private:
    std::filesystem::path path_;
};

// A UTF-8 path as a std::filesystem::path (std::string would mean the ANSI code page on Windows).
inline std::filesystem::path fs_path(std::string_view utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

} // namespace degitx::test
