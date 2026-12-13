// Statements below DEGITX_LOG_MIN_LEVEL are compiled out: still type-checked, never run.
#define DEGITX_LOG_MIN_LEVEL DEGITX_LOG_LEVEL_WARN

#include <degitx/log/logger.hpp>

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "log/capture_sink.hpp"

namespace degitx::log {
namespace {

DEGITX_LOG_CATEGORY(kMinLevelTest, "test.min_level");

using MinLevelTest = test::LogTest;

int g_evaluations = 0;

int counted(int value) {
    ++g_evaluations;
    return value;
}

TEST_F(MinLevelTest, LessSevereStatementsAreRemoved) {
    ASSERT_TRUE(set_levels("trace"));
    g_evaluations = 0;
    DEGITX_LOG_TRACE(kMinLevelTest, "{}", counted(1));
    DEGITX_LOG_DEBUG(kMinLevelTest, "{}", counted(2));
    DEGITX_LOG_INFO(kMinLevelTest, "{}", counted(3));
    DEGITX_LOG_WARN(kMinLevelTest, "{}", counted(4));
    DEGITX_LOG_ERROR(kMinLevelTest, "{}", counted(5));
    EXPECT_EQ(g_evaluations, 2);
    EXPECT_EQ(sink().messages(), (std::vector<std::string>{"4", "5"}));
}

} // namespace
} // namespace degitx::log
