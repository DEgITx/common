#include <degitx/core/platform.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/mapped_file.hpp>

#include <gtest/gtest.h>
#include <support/temp_dir.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace degitx::sys {
namespace {

using test::fs_path;
using test::TempDir;

std::string pattern(std::size_t size) {
    std::string text(size, '\0');
    for (std::size_t i = 0; i < size; ++i) {
        text[i] = static_cast<char>('a' + (i * 7 % 26));
    }
    return text;
}

TEST(FileTest, WriteAndReadBack) {
    const TempDir dir;
    const std::string path = dir.file("a.txt");
    ASSERT_TRUE(write_file(path, "hello\nworld"));
    EXPECT_EQ(read_file(path).value(), "hello\nworld");
    ASSERT_TRUE(write_file(path, "x")); // truncates
    EXPECT_EQ(read_file(path).value(), "x");
    ASSERT_TRUE(write_file(path, ""));
    EXPECT_EQ(read_file(path).value(), "");
    // Binary data, larger than the first read and not a power of two.
    const std::string big = pattern((std::size_t{1} << 20U) + 3) + std::string(5, '\0');
    ASSERT_TRUE(write_file(path, big));
    EXPECT_EQ(read_file(path).value(), big);
}

TEST(FileTest, ReadErrors) {
    const TempDir dir;
    const std::string missing = dir.file("missing.txt");
    const Result<std::string> result = read_file(missing);
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), Errc::not_found);
    EXPECT_TRUE(result.error().message().starts_with("opening '" + missing + "': "))
        << result.error().message();

    const std::string path = dir.file("ten.txt");
    ASSERT_TRUE(write_file(path, "0123456789"));
    EXPECT_EQ(read_file(path, 10).value(), "0123456789");
    const Result<std::string> limited = read_file(path, 9);
    ASSERT_FALSE(limited);
    EXPECT_EQ(limited.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(limited.error().message(),
              "reading '" + path + "': larger than the limit of 9 bytes");
    EXPECT_EQ(read_file(path, 0).error().code(), Errc::limit_exceeded);

    const Result<std::string> nul = read_file(std::string_view("a\0b", 3));
    ASSERT_FALSE(nul);
    EXPECT_EQ(nul.error().code(), Errc::invalid_argument);
}

#if DEGITX_OS_LINUX || DEGITX_OS_ANDROID
TEST(FileTest, ReadsFilesWithoutASize) {
    // /proc files report a size of 0.
    const Result<std::string> status = read_file("/proc/self/status");
    ASSERT_TRUE(status) << status.error().message();
    EXPECT_NE(status->find("Pid:"), std::string::npos);
}
#endif

#if DEGITX_OS_WINDOWS
TEST(FileTest, InvalidUtf8PathOnWindows) {
    const Result<std::string> result = read_file("bad\xFF.txt");
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code(), Errc::invalid_argument);
}
#endif

TEST(FileTest, NonAsciiPaths) {
    const TempDir dir;
    const std::string path = dir.file("\xD1\x82\xD0\xB5\xD1\x81\xD1\x82 \xF0\x9F\x98\x80.txt");
    ASSERT_TRUE(write_file(path, "ok"));
    EXPECT_TRUE(std::filesystem::exists(fs_path(path)));
    EXPECT_EQ(read_file(path).value(), "ok");
}

TEST(FileTest, OpenModes) {
    const TempDir dir;
    const std::string path = dir.file("log.txt");
    EXPECT_EQ(File::open(path, OpenMode::read).error().code(), Errc::not_found);
    {
        Result<File> file = File::open(path, OpenMode::create_new);
        ASSERT_TRUE(file);
        ASSERT_TRUE(file->write("one\n"));
        EXPECT_EQ(file->size().value(), 4U);
        ASSERT_TRUE(file->sync());
        ASSERT_TRUE(file->close());
        EXPECT_FALSE(file->is_open());
        EXPECT_TRUE(file->close()); // closing twice is harmless
    }
    EXPECT_EQ(File::open(path, OpenMode::create_new).error().code(), Errc::already_exists);
    {
        Result<File> file = File::open(path, OpenMode::append);
        ASSERT_TRUE(file);
        ASSERT_TRUE(file->write("two\n"));
    }
    EXPECT_EQ(read_file(path).value(), "one\ntwo\n");

    Result<File> file = File::open(path, OpenMode::read);
    ASSERT_TRUE(file);
    std::array<std::byte, 3> buffer{};
    std::string text;
    for (;;) {
        const Result<std::size_t> count = file->read(buffer);
        ASSERT_TRUE(count);
        if (*count == 0) {
            break;
        }
        text.append(reinterpret_cast<const char*>(buffer.data()), *count);
    }
    EXPECT_EQ(text, "one\ntwo\n");

    File moved = std::move(*file);
    EXPECT_TRUE(moved.is_open());
    EXPECT_FALSE(file->is_open()); // NOLINT(bugprone-use-after-move): moved-from state
    EXPECT_FALSE(File().is_open());
}

TEST(FileTest, AtomicWriteReplaces) {
    const TempDir dir;
    const std::string path = dir.file("state.json");
    ASSERT_TRUE(write_file_atomic(path, "{\"v\":1}")); // creates
    EXPECT_EQ(read_file(path).value(), "{\"v\":1}");
    ASSERT_TRUE(write_file_atomic(path, "{\"v\":2}")); // replaces
    EXPECT_EQ(read_file(path).value(), "{\"v\":2}");
    EXPECT_EQ(dir.count(), 1U); // no temporary file left behind

    // A missing directory: the error names the path, nothing is left behind.
    const Status status = write_file_atomic(dir.file("no/such/dir.json"), "x");
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code(), Errc::not_found);
    EXPECT_EQ(dir.count(), 1U);
}

#if DEGITX_OS_POSIX
TEST(FileTest, AtomicWriteKeepsPermissions) {
    const TempDir dir;
    const std::string path = dir.file("secret.json");
    ASSERT_TRUE(write_file(path, "a"));
    std::filesystem::permissions(fs_path(path), std::filesystem::perms::owner_read |
                                                    std::filesystem::perms::owner_write);
    ASSERT_TRUE(write_file_atomic(path, "b"));
    EXPECT_EQ(std::filesystem::status(fs_path(path)).permissions(),
              std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
}
#endif

TEST(FileTest, RenameAndRemove) {
    const TempDir dir;
    const std::string a = dir.file("a");
    const std::string b = dir.file("b");
    ASSERT_TRUE(write_file(a, "A"));
    ASSERT_TRUE(write_file(b, "B"));
    ASSERT_TRUE(rename_file(a, b)); // replaces b
    EXPECT_EQ(read_file(b).value(), "A");
    EXPECT_EQ(read_file(a).error().code(), Errc::not_found);
    ASSERT_TRUE(remove_file(b));
    const Status again = remove_file(b);
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), Errc::not_found);
    EXPECT_TRUE(again.error().message().starts_with("removing '" + b + "': "));
    EXPECT_EQ(rename_file(a, b).error().code(), Errc::not_found);
}

TEST(MappedFileTest, MapsContents) {
    const TempDir dir;
    const std::string path = dir.file("data.bin");
    const std::string data = pattern(100000);
    ASSERT_TRUE(write_file(path, data));
    Result<MappedFile> mapped = MappedFile::open(path);
    ASSERT_TRUE(mapped) << mapped.error().message();
    EXPECT_EQ(mapped->size(), data.size());
    EXPECT_EQ(mapped->text(), data);
    EXPECT_EQ(mapped->bytes().size(), data.size());

    // The mapping survives replacing the file (the supported way to update mapped files).
    ASSERT_TRUE(write_file_atomic(path, "new"));
    EXPECT_EQ(mapped->text(), data);
    EXPECT_EQ(read_file(path).value(), "new");

    MappedFile moved = std::move(*mapped);
    EXPECT_EQ(moved.text(), data);
    EXPECT_TRUE(mapped->empty()); // NOLINT(bugprone-use-after-move): moved-from state
}

TEST(MappedFileTest, EmptyAndMissingFiles) {
    const TempDir dir;
    const std::string path = dir.file("empty");
    ASSERT_TRUE(write_file(path, ""));
    Result<MappedFile> empty = MappedFile::open(path);
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->empty());
    EXPECT_EQ(empty->text(), "");
    EXPECT_EQ(MappedFile::open(dir.file("missing")).error().code(), Errc::not_found);
}

// A file past 4 GiB: 32-bit targets cannot map it whole, and its size must not be truncated to a
// std::size_t (a 5 GiB file would map its first GiB); 64-bit targets map all of it. Sparse on
// Linux and Android; NTFS reserves the space without writing it.
TEST(MappedFileTest, LargerThanFourGiB) {
    const TempDir dir;
    const std::string path = dir.file("huge.bin");
    ASSERT_TRUE(write_file(path, "x"));
    constexpr std::uintmax_t kSize = std::uintmax_t{5} << 30U;
    std::error_code error;
    std::filesystem::resize_file(fs_path(path), kSize, error);
    if (error) {
        GTEST_SKIP() << "cannot create a 5 GiB file here: " << error.message();
    }
    const Result<MappedFile> mapped = MappedFile::open(path);
    if constexpr (DEGITX_ARCH_64BIT) {
        ASSERT_TRUE(mapped) << mapped.error().message();
        EXPECT_EQ(mapped->size(), kSize);
        EXPECT_EQ(mapped->text().front(), 'x');
    } else {
        ASSERT_FALSE(mapped);
        EXPECT_EQ(mapped.error().code(), Errc::limit_exceeded);
        EXPECT_NE(mapped.error().message().find("larger than the address space"),
                  std::string::npos);
    }
}

} // namespace
} // namespace degitx::sys
