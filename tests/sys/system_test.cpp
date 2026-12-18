#include <degitx/core/platform.hpp>
#include <degitx/core/utf16.hpp>
#include <degitx/sys/environment.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/process.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/sys/thread.hpp>

#include <gtest/gtest.h>
#include <support/temp_dir.hpp>

#if DEGITX_OS_APPLE
#include <pthread.h>
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>
#include <thread>
#include <vector>

namespace degitx::sys {
namespace {

// Sets a variable for one test (tests run single-threaded, so setenv is safe here). The value is
// UTF-8; on Windows it is set as UTF-16 (narrow _putenv_s would use the ANSI code page).
void set_test_env(const char* name, const char* value) {
#if DEGITX_OS_WINDOWS
    const std::u16string wide_name = utf8_to_utf16(name).value();
    const std::u16string wide_value = utf8_to_utf16(value).value();
    ASSERT_EQ(_wputenv_s(reinterpret_cast<const wchar_t*>(wide_name.c_str()),
                         reinterpret_cast<const wchar_t*>(wide_value.c_str())),
              0);
#else
    ASSERT_EQ(setenv(name, value, 1), 0); // NOLINT(concurrency-mt-unsafe)
#endif
}

TEST(EnvironmentTest, GetEnv) {
    EXPECT_TRUE(get_env("PATH").has_value());
    EXPECT_FALSE(get_env("DEGITX_SURELY_NOT_SET_42").has_value());
    EXPECT_FALSE(get_env("").has_value());
    EXPECT_FALSE(get_env("A=B").has_value());
    EXPECT_FALSE(get_env(std::string_view("PATH\0X", 6)).has_value());

    set_test_env("DEGITX_TEST_VALUE", "\xD1\x82\xD0\xB5\xD1\x81\xD1\x82 value");
    EXPECT_EQ(get_env("DEGITX_TEST_VALUE"), "\xD1\x82\xD0\xB5\xD1\x81\xD1\x82 value");
    const std::string long_value(5000, 'x'); // beyond the first buffer on Windows
    set_test_env("DEGITX_TEST_VALUE", long_value.c_str());
    EXPECT_EQ(get_env("DEGITX_TEST_VALUE"), long_value);
}

TEST(SecureRandomTest, FillsBuffers) {
    std::array<std::byte, 32> a{};
    std::array<std::byte, 32> b{};
    secure_random(a);
    secure_random(b);
    EXPECT_NE(a, b);
    EXPECT_NE(secure_random_u64(), secure_random_u64());

    // Roughly uniform: about 1/256 of a large buffer is zero.
    std::vector<std::byte> big(1 << 20);
    secure_random(big);
    const auto zeros = std::count(big.begin(), big.end(), std::byte{0});
    EXPECT_GT(zeros, 3500);
    EXPECT_LT(zeros, 4700);
    secure_random({}); // an empty request is fine
}

TEST(ProcessTest, IdAndExecutable) {
    EXPECT_NE(process_id(), 0U);
    const Result<std::string> path = executable_path();
    ASSERT_TRUE(path) << path.error().message();
    const std::filesystem::path fs = test::fs_path(*path);
    EXPECT_TRUE(fs.is_absolute()) << *path;
    EXPECT_TRUE(std::filesystem::exists(fs)) << *path;
    EXPECT_TRUE(fs.stem() == std::filesystem::path("degitx_test_sys")) << *path;
}

TEST(ProcessTest, HostName) {
    const Result<std::string> name = host_name();
    ASSERT_TRUE(name) << name.error().message();
    EXPECT_FALSE(name->empty());
    EXPECT_EQ(name->find('\0'), std::string::npos);
}

#if DEGITX_OS_APPLE
std::string thread_name() {
    std::array<char, 64> name{};
    pthread_getname_np(pthread_self(), name.data(), name.size());
    return name.data();
}
#elif DEGITX_OS_POSIX
// pthread_getname_np needs Android API 26; the kernel shows the name in /proc.
std::string thread_name() {
    std::string name =
        read_file(std::format("/proc/self/task/{}/comm", current_thread_id())).value_or("");
    if (name.ends_with('\n')) {
        name.pop_back();
    }
    return name;
}
#endif

TEST(ThreadTest, IdsAndNames) {
    const std::uint64_t main_id = current_thread_id();
    EXPECT_NE(main_id, 0U);
    EXPECT_EQ(current_thread_id(), main_id);
    std::uint64_t other_id = 0;
    std::string short_name;
    std::string long_name;
    std::thread thread([&] {
        other_id = current_thread_id();
        set_current_thread_name("worker-1");
#if DEGITX_OS_POSIX
        short_name = thread_name();
#endif
        // 14 ASCII bytes, then a two-byte character that must not be split at 15.
        set_current_thread_name("abcdefghijklmn\xD0\x96xyz");
#if DEGITX_OS_POSIX
        long_name = thread_name();
#endif
    });
    thread.join();
    EXPECT_NE(other_id, 0U);
    EXPECT_NE(other_id, main_id);
#if DEGITX_OS_POSIX
    EXPECT_EQ(short_name, "worker-1");
#if DEGITX_OS_APPLE
    EXPECT_EQ(long_name, "abcdefghijklmn\xD0\x96xyz");
#else
    EXPECT_EQ(long_name, "abcdefghijklmn");
#endif
#endif
}

} // namespace
} // namespace degitx::sys
