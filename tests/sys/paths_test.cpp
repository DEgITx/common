#include <degitx/core/platform.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/paths.hpp>

#include <gtest/gtest.h>
#include <support/temp_dir.hpp>

#include <filesystem>
#include <string>
#include <string_view>

namespace degitx::sys {
namespace {

using test::fs_path;
using test::TempDir;

TEST(PathsTest, JoinPath) {
    EXPECT_EQ(join_path("a", "b"), "a/b");
    EXPECT_EQ(join_path("a/", "b/c"), "a/b/c");
    EXPECT_EQ(join_path("/", "b"), "/b");
    EXPECT_EQ(join_path("", "b"), "b");
    EXPECT_EQ(join_path("a", ""), "a");
    EXPECT_EQ(join_path("", ""), "");
    EXPECT_EQ(join_path("", "/b"), "/b"); // nothing to be inside of
    // Never out of the directory by being absolute.
    EXPECT_EQ(join_path("a", "/etc/passwd"), "a/etc/passwd");
    EXPECT_EQ(join_path("a/", "//b"), "a/b");
    EXPECT_EQ(join_path("a", "///"), "a");
#if DEGITX_OS_WINDOWS
    EXPECT_EQ(join_path("C:\\a\\", "b"), "C:\\a\\b");
    EXPECT_EQ(join_path("C:\\a", "\\b"), "C:\\a/b");
#else
    EXPECT_EQ(join_path("a\\", "\\b"), "a\\/\\b"); // a character like any other
#endif
}

TEST(PathsTest, ParentPathAndFileName) {
    struct Case {
        std::string_view path;
        std::string_view parent;
        std::string_view name;
    };
    for (const Case& c : {
             Case{"a/b/c", "a/b", "c"},
             Case{"a/b/c/", "a/b", "c"},
             Case{"a/b//c//", "a/b", "c"},
             Case{"a", "", "a"},
             Case{"a/", "", "a"},
             Case{"", "", ""},
             Case{"/", "", ""},
             Case{"//", "", ""},
             Case{"/a", "/", "a"},
             Case{"/a/b", "/a", "b"},
             Case{"..", "", ".."},
             Case{"a/..", "a", ".."},
             Case{"a/.hidden", "a", ".hidden"},
#if DEGITX_OS_WINDOWS
             Case{"a\\b/c", "a\\b", "c"},
             Case{"a/b\\c\\", "a/b", "c"},
             Case{"C:\\", "", ""},
             Case{"C:\\a", "C:\\", "a"},
             Case{"C:/a/b", "C:/a", "b"},
             Case{"C:a", "C:", "a"},
#else
             Case{"a\\b", "", "a\\b"},
             Case{"C:/a", "C:", "a"},
#endif
         }) {
        EXPECT_EQ(parent_path(c.path), c.parent) << c.path;
        EXPECT_EQ(file_name(c.path), c.name) << c.path;
    }
}

TEST(PathsTest, AppDirectories) {
    EXPECT_EQ(app_dir(AppDir::config, "").error().code(), Errc::invalid_argument);
    EXPECT_EQ(app_dir(AppDir::config, "..").error().code(), Errc::invalid_argument);
    EXPECT_EQ(app_dir(AppDir::config, "a/b").error().code(), Errc::invalid_argument);
    EXPECT_EQ(app_dir(AppDir::config, "a\\b").error().code(), Errc::invalid_argument);
#if DEGITX_OS_ANDROID
    EXPECT_EQ(app_dir(AppDir::config, "degitx").error().code(), Errc::unsupported);
#else
    for (const AppDir dir : {AppDir::config, AppDir::data, AppDir::cache, AppDir::logs}) {
        const Result<std::string> path = app_dir(dir, "degitx-test");
        ASSERT_TRUE(path) << path.error().message();
        EXPECT_TRUE(fs_path(*path).is_absolute()) << *path;
        EXPECT_NE(path->find("degitx-test"), std::string::npos) << *path;
        EXPECT_FALSE(path->ends_with('/') || path->ends_with('\\')) << *path;
    }
    EXPECT_NE(*app_dir(AppDir::cache, "x"), *app_dir(AppDir::logs, "x"));
#endif
}

TEST(PathsTest, TempDir) {
    const Result<std::string> path = temp_dir();
#if DEGITX_OS_ANDROID
    if (!path) {
        EXPECT_EQ(path.error().code(), Errc::unsupported);
        return;
    }
#endif
    ASSERT_TRUE(path) << path.error().message();
    EXPECT_TRUE(std::filesystem::is_directory(fs_path(*path))) << *path;
}

TEST(CreateDirectoriesTest, CreatesNestedDirectories) {
    const TempDir dir;
    const std::string nested = dir.file("a/b/\xD1\x82\xD0\xB5\xD1\x81\xD1\x82");
    ASSERT_TRUE(create_directories(nested));
    EXPECT_TRUE(std::filesystem::is_directory(fs_path(nested)));
    EXPECT_TRUE(create_directories(nested)); // already there
    ASSERT_TRUE(write_file(nested + "/f.txt", "x"));

    const std::string file = dir.file("file");
    ASSERT_TRUE(write_file(file, "x"));
    const Status blocked = create_directories(file + "/sub");
    ASSERT_FALSE(blocked);
    EXPECT_TRUE(blocked.error().message().starts_with("creating directory '"))
        << blocked.error().message();
    EXPECT_EQ(create_directories("bad\xFF").error().code(), Errc::invalid_argument);
}

} // namespace
} // namespace degitx::sys
