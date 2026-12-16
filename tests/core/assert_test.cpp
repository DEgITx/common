#include <degitx/core/assert.hpp>

#include <gtest/gtest.h>

#include <cstdio>

namespace {

constexpr int checked_divide(int a, int b) {
    DEGITX_CHECK(b != 0);
    DEGITX_ASSERT_MSG(a >= 0, "a = {}", a);
    return a / b;
}

// Assertions are usable in constant evaluation (a failing one would not compile).
static_assert(checked_divide(8, 2) == 4);

TEST(Assert, PassingCheckEvaluatesConditionOnce) {
    int evaluations = 0;
    DEGITX_CHECK(++evaluations == 1);
    DEGITX_CHECK_MSG(++evaluations == 2, "never formatted {}", evaluations);
    EXPECT_EQ(evaluations, 2);
}

TEST(Assert, KindNames) {
    EXPECT_EQ(degitx::to_string(degitx::AssertKind::assertion), "assertion failed");
    EXPECT_EQ(degitx::to_string(degitx::AssertKind::check), "check failed");
    EXPECT_EQ(degitx::to_string(degitx::AssertKind::unreachable), "unreachable code reached");
}

TEST(AssertDeathTest, FailedCheckReportsExpressionAndLocation) {
    const int value = 3;
    EXPECT_DEATH_IF_SUPPORTED(DEGITX_CHECK(value == 4),
                              "check failed: value == 4.*\n.*assert_test\\.cpp:");
}

TEST(AssertDeathTest, FailedCheckMessageIsFormatted) {
    const int value = 42;
    EXPECT_DEATH_IF_SUPPORTED(DEGITX_CHECK_MSG(value < 0, "value is {} ({})", value, "positive"),
                              "check failed: value < 0 - value is 42 \\(positive\\)");
}

#if DEGITX_ASSERTS_ENABLED

TEST(AssertDeathTest, FailedAssertAborts) {
    EXPECT_DEATH_IF_SUPPORTED(DEGITX_ASSERT(1 + 1 == 3), "assertion failed: 1 \\+ 1 == 3");
    EXPECT_DEATH_IF_SUPPORTED(DEGITX_ASSERT_MSG(false, "with {}", "text"),
                              "assertion failed: false - with text");
}

TEST(AssertDeathTest, UnreachableAborts) {
    EXPECT_DEATH_IF_SUPPORTED(DEGITX_UNREACHABLE(), "unreachable code reached");
}

#else

TEST(Assert, DisabledAssertDoesNotEvaluate) {
    int evaluations = 0;
    DEGITX_ASSERT(++evaluations == 100);
    DEGITX_ASSERT_MSG(++evaluations == 100, "{}", ++evaluations);
    EXPECT_EQ(evaluations, 0);
}

#endif

void custom_handler(const degitx::AssertFailure& failure) noexcept {
    std::fprintf(stderr, "custom handler: %.*s / %.*s\n",
                 static_cast<int>(failure.expression.size()), failure.expression.data(),
                 static_cast<int>(failure.message.size()), failure.message.data());
    std::fflush(stderr);
    // Returns on purpose: the library must abort anyway.
}

void failing_handler(const degitx::AssertFailure& /*failure*/) noexcept {
    DEGITX_CHECK_MSG(false, "inside the handler");
}

TEST(AssertDeathTest, CustomHandlerIsCalledAndProcessStillAborts) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            degitx::set_assert_handler(&custom_handler);
            DEGITX_CHECK_MSG(2 < 1, "custom {}", 7);
        },
        "custom handler: 2 < 1 / custom 7");
}

TEST(AssertDeathTest, FailureInsideHandlerDoesNotRecurse) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            degitx::set_assert_handler(&failing_handler);
            DEGITX_CHECK(false);
        },
        "check failed: false - inside the handler");
}

TEST(Assert, SetHandlerReturnsPrevious) {
    EXPECT_EQ(degitx::set_assert_handler(&custom_handler), nullptr);
    EXPECT_EQ(degitx::set_assert_handler(nullptr), &custom_handler);
    EXPECT_EQ(degitx::set_assert_handler(nullptr), nullptr);
}

} // namespace
