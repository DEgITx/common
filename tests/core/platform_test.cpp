#include <degitx/core/platform.hpp>

#include <gtest/gtest.h>

#include <cstddef>

namespace {

TEST(Platform, ExactlyOneOperatingSystem) {
    constexpr int count =
        DEGITX_OS_WINDOWS + DEGITX_OS_LINUX + DEGITX_OS_ANDROID + DEGITX_OS_MACOS + DEGITX_OS_IOS;
    EXPECT_EQ(count, 1);
}

TEST(Platform, DerivedOperatingSystemGroups) {
    EXPECT_EQ(DEGITX_OS_APPLE, DEGITX_OS_MACOS || DEGITX_OS_IOS);
    EXPECT_EQ(DEGITX_OS_POSIX, !DEGITX_OS_WINDOWS);
}

TEST(Platform, ExactlyOneArchitecture) {
    EXPECT_EQ(DEGITX_ARCH_X64 + DEGITX_ARCH_X86_32 + DEGITX_ARCH_ARM64 + DEGITX_ARCH_ARM32, 1);
}

TEST(Platform, DerivedArchitectureGroups) {
    EXPECT_EQ(DEGITX_ARCH_X86_FAMILY, DEGITX_ARCH_X64 || DEGITX_ARCH_X86_32);
    EXPECT_EQ(DEGITX_ARCH_ARM_FAMILY, DEGITX_ARCH_ARM64 || DEGITX_ARCH_ARM32);
    EXPECT_EQ(DEGITX_ARCH_64BIT, DEGITX_ARCH_X64 || DEGITX_ARCH_ARM64);
    EXPECT_EQ(sizeof(void*), DEGITX_ARCH_64BIT ? 8U : 4U);
    EXPECT_EQ(sizeof(std::size_t), sizeof(void*));
}

TEST(Platform, ExactlyOneCompilerFamily) {
    EXPECT_EQ(DEGITX_COMPILER_CLANG + DEGITX_COMPILER_GCC + DEGITX_COMPILER_MSVC, 1);
}

TEST(Platform, MsvcAbiMatchesCompilerFamily) {
#if DEGITX_COMPILER_MSVC
    EXPECT_EQ(DEGITX_COMPILER_MSVC_ABI, 1);
#endif
#if DEGITX_COMPILER_GCC
    EXPECT_EQ(DEGITX_COMPILER_MSVC_ABI, 0);
#endif
    EXPECT_EQ(DEGITX_COMPILER_CLANG_CL, DEGITX_COMPILER_CLANG && DEGITX_COMPILER_MSVC_ABI);
}

TEST(Platform, LanguageLevelIsAtLeastCxx20) {
    EXPECT_GE(DEGITX_CPLUSPLUS, 202002L);
}

} // namespace
