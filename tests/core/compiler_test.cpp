#include <degitx/core/compiler.hpp>

#include <gtest/gtest.h>

namespace {

struct Empty {};

struct WithEmptyMember {
    int value;
    DEGITX_NO_UNIQUE_ADDRESS Empty empty;
};

static_assert(sizeof(WithEmptyMember) == sizeof(int), "DEGITX_NO_UNIQUE_ADDRESS is not honoured");

DEGITX_FORCEINLINE int forced(int v) {
    return v + 1;
}

DEGITX_NOINLINE DEGITX_COLD int cold(int v) {
    return v - 1;
}

TEST(Compiler, UniqueNamesDoNotCollideOnOneLine) {
    // clang-format off
    [[maybe_unused]] const int DEGITX_UNIQUE_NAME(x_) = 1; [[maybe_unused]] const int DEGITX_UNIQUE_NAME(x_) = 2;
    // clang-format on
    SUCCEED();
}

TEST(Compiler, InlineControlAttributesCompile) {
    EXPECT_EQ(forced(1), 2);
    EXPECT_EQ(cold(1), 0);
}

TEST(Compiler, Concat) {
    const int DEGITX_CONCAT(joined, _name) = 5;
    EXPECT_EQ(joined_name, 5);
}

} // namespace
