#include <degitx/log/category.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <string_view>
#include <vector>

namespace degitx::log {
namespace {

DEGITX_LOG_CATEGORY(kTest, "test");
DEGITX_LOG_CATEGORY(kTestNet, "test.net");
DEGITX_LOG_CATEGORY(kTestNetTls, "test.net.tls");
DEGITX_LOG_CATEGORY(kTestNetwork, "test.network");

static_assert(Category::is_valid_name("a.b-c_D9"));
static_assert(!Category::is_valid_name(""));
static_assert(!Category::is_valid_name("a b"));
static_assert(!Category::is_valid_name("a=b"));
static_assert(!Category::is_valid_name("кот"));

class CategoryTest : public ::testing::Test {
protected:
    void TearDown() override { ASSERT_TRUE(set_levels("info")); }
};

TEST_F(CategoryTest, LevelNames) {
    const std::vector<Level> levels = {Level::trace, Level::debug, Level::info,
                                       Level::warn,  Level::error, Level::off};
    for (const Level level : levels) {
        const Result<Level> parsed = parse_level(to_string(level));
        ASSERT_TRUE(parsed) << to_string(level);
        EXPECT_EQ(*parsed, level);
    }
    EXPECT_EQ(parse_level("WARNING").value(), Level::warn);
    EXPECT_EQ(parse_level("Debug").value(), Level::debug);

    const Result<Level> bad = parse_level("verbose");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error(), Errc::invalid_argument);
    EXPECT_EQ(bad.error().message(), "unknown log level 'verbose'");
    EXPECT_FALSE(parse_level(""));
    EXPECT_FALSE(parse_level(" info"));
}

TEST_F(CategoryTest, EnabledComparesWithTheThreshold) {
    Category category{"local"};
    EXPECT_EQ(category.name(), "local");
    EXPECT_EQ(category.level(), kDefaultLevel);
    EXPECT_FALSE(category.enabled(Level::debug));
    EXPECT_TRUE(category.enabled(Level::info));
    EXPECT_TRUE(category.enabled(Level::error));
    // "off" is a threshold, never the level of a record.
    category.set_level(Level::trace);
    EXPECT_TRUE(category.enabled(Level::trace));
    EXPECT_FALSE(category.enabled(Level::off));
    category.set_level(Level::off);
    EXPECT_FALSE(category.enabled(Level::error));
}

TEST_F(CategoryTest, DefaultLevelAppliesToAll) {
    ASSERT_TRUE(set_levels("warn"));
    EXPECT_EQ(kTest.level(), Level::warn);
    EXPECT_EQ(kTestNetTls.level(), Level::warn);
    ASSERT_TRUE(set_levels("Error"));
    EXPECT_EQ(kTestNet.level(), Level::error);
    // An empty specification restores the default.
    ASSERT_TRUE(set_levels(""));
    EXPECT_EQ(kTestNet.level(), kDefaultLevel);
}

TEST_F(CategoryTest, OverridesCoverDescendants) {
    ASSERT_TRUE(set_levels(" info , test.net = debug "));
    EXPECT_EQ(kTest.level(), Level::info);
    EXPECT_EQ(kTestNet.level(), Level::debug);
    EXPECT_EQ(kTestNetTls.level(), Level::debug);
    // A name prefix that is not a dotted ancestor does not match.
    EXPECT_EQ(kTestNetwork.level(), Level::info);
}

TEST_F(CategoryTest, LongestOverrideWins) {
    ASSERT_TRUE(set_levels("test.net.tls=error,test.net=trace,off"));
    EXPECT_EQ(kTest.level(), Level::off);
    EXPECT_EQ(kTestNet.level(), Level::trace);
    EXPECT_EQ(kTestNetTls.level(), Level::error);
    ASSERT_TRUE(set_levels("test=debug"));
    EXPECT_EQ(kTestNetTls.level(), Level::debug);
    EXPECT_EQ(kTestNetwork.level(), Level::debug);
}

TEST_F(CategoryTest, LaterItemsWin) {
    ASSERT_TRUE(set_levels("error,test.net=debug,,warn,test.net=trace"));
    EXPECT_EQ(kTest.level(), Level::warn);
    EXPECT_EQ(kTestNet.level(), Level::trace);
}

TEST_F(CategoryTest, MalformedSpecificationKeepsLevels) {
    ASSERT_TRUE(set_levels("test.net=debug"));
    const auto rejected = [](std::string_view specification, std::string_view message) {
        const Status status = set_levels(specification);
        ASSERT_FALSE(status) << specification;
        EXPECT_EQ(status.error(), Errc::invalid_argument);
        EXPECT_EQ(status.error().message(), message);
    };
    rejected("info,test.net=loud", "log levels: unknown log level 'loud'");
    rejected("loud", "log levels: unknown log level 'loud'");
    rejected("=debug", "log levels: invalid category name in '=debug'");
    rejected("a b=debug", "log levels: invalid category name in 'a b=debug'");
    rejected("test=", "log levels: unknown log level ''");
    EXPECT_EQ(kTestNet.level(), Level::debug);
    EXPECT_EQ(kTest.level(), Level::info);
}

TEST_F(CategoryTest, SetLevelLastsUntilTheNextSpecification) {
    kTest.set_level(Level::trace);
    EXPECT_EQ(kTest.level(), Level::trace);
    ASSERT_TRUE(set_levels("info"));
    EXPECT_EQ(kTest.level(), Level::info);
}

TEST_F(CategoryTest, LateRegistrationTakesTheSpecification) {
    ASSERT_TRUE(set_levels("info,test.late=error"));
    Category late{"test.late"};
    EXPECT_EQ(late.level(), kDefaultLevel);
    {
        const detail::CategoryRegistration registration{late};
        EXPECT_EQ(late.level(), Level::error);
        ASSERT_TRUE(set_levels("test.late=debug"));
        EXPECT_EQ(late.level(), Level::debug);
        const std::vector<CategoryInfo> listed = categories();
        EXPECT_TRUE(std::ranges::any_of(listed, [](const CategoryInfo& info) {
            return info.name == "test.late" && info.level == Level::debug;
        }));
    }
    // Unregistered: no longer listed or updated.
    ASSERT_TRUE(set_levels("test.late=warn"));
    EXPECT_EQ(late.level(), Level::debug);
    const std::vector<CategoryInfo> listed = categories();
    EXPECT_TRUE(std::ranges::none_of(
        listed, [](const CategoryInfo& info) { return info.name == "test.late"; }));
}

TEST_F(CategoryTest, CategoriesAreListedSorted) {
    ASSERT_TRUE(set_levels("info,test.net=debug"));
    const std::vector<CategoryInfo> listed = categories();
    EXPECT_TRUE(std::ranges::is_sorted(listed, {}, &CategoryInfo::name));
    const auto find = [&](std::string_view name) {
        return std::ranges::find(listed, name, &CategoryInfo::name);
    };
    ASSERT_NE(find("test"), listed.end());
    ASSERT_NE(find("test.net"), listed.end());
    EXPECT_EQ(find("test.net")->level, Level::debug);
    // The library's own categories are registered too.
    EXPECT_NE(find("degitx.log"), listed.end());
}

} // namespace
} // namespace degitx::log
