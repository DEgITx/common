// Query parameters: lazy iteration and building.

#include <degitx/url/query.hpp>
#include <degitx/url/url.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::url {
namespace {

using Pairs = std::vector<std::pair<std::string_view, std::string_view>>;

Pairs collect(std::string_view query) {
    Pairs pairs;
    for (const QueryParam& param : query_params(query)) {
        pairs.emplace_back(param.name, param.value);
    }
    return pairs;
}

TEST(QueryTest, IteratesParameters) {
    EXPECT_EQ(collect("a=1&b=&c&&d=x%20y+z&=v&e=f=g"),
              (Pairs{{"a", "1"}, {"b", ""}, {"c", ""}, {"d", "x%20y+z"}, {"", "v"}, {"e", "f=g"}}));
    EXPECT_EQ(collect(""), Pairs{});
    EXPECT_EQ(collect("&&&"), Pairs{});
    EXPECT_EQ(collect("a&"), (Pairs{{"a", ""}}));
    EXPECT_EQ(collect("&a"), (Pairs{{"a", ""}}));
}

TEST(QueryTest, DecodesNamesAndValues) {
    const Url url = Url::parse("http://h/?q=rss+%26+atom&n%C3%A4me=%E2%82%AC").value();
    const QueryParams params = query_params(url.query().value_or(""));
    auto it = params.begin();
    ASSERT_NE(it, params.end());
    EXPECT_EQ(it->decoded_name().value(), "q");
    EXPECT_EQ(it->decoded_value().value(), "rss & atom");
    ++it;
    EXPECT_EQ(it->decoded_name().value(), "n\xC3\xA4me");
    EXPECT_EQ((*it).decoded_value().value(), "\xE2\x82\xAC");
    EXPECT_EQ(++it, params.end());

    const QueryParam bad{.name = "a%", .value = "%zz"};
    EXPECT_EQ(bad.decoded_name().error().code(), Errc::parse_error);
    EXPECT_EQ(bad.decoded_value().error().code(), Errc::parse_error);
}

TEST(QueryTest, IsAForwardRange) {
    const QueryParams params = query_params("a=1&b=2&c=3");
    EXPECT_EQ(std::distance(params.begin(), params.end()), 3);
    auto it = params.begin();
    const auto copy = it++;
    EXPECT_EQ(copy->name, "a");
    EXPECT_EQ(it->name, "b");
    EXPECT_TRUE(
        std::ranges::any_of(params, [](const QueryParam& param) { return param.name == "c"; }));
    static_assert(std::forward_iterator<QueryParams::Iterator>);
}

TEST(QueryTest, BuildsQueries) {
    std::string query;
    append_query_param(query, "q", "rss & atom");
    append_query_param(query, "page", "2");
    append_query_param(query, "a b", "");
    append_query_param(query, "~", "\xE2\x82\xAC");
    EXPECT_EQ(query, "q=rss+%26+atom&page=2&a+b=&%7E=%E2%82%AC");
    EXPECT_TRUE(Url::parse("http://h/?" + query).has_value());

    std::vector<std::pair<std::string, std::string>> owned;
    for (const QueryParam& param : query_params(query)) {
        owned.emplace_back(param.decoded_name().value(), param.decoded_value().value());
    }
    EXPECT_EQ(owned, (std::vector<std::pair<std::string, std::string>>{
                         {"q", "rss & atom"}, {"page", "2"}, {"a b", ""}, {"~", "\xE2\x82\xAC"}}));
}

} // namespace
} // namespace degitx::url
