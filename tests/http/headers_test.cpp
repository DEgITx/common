// Headers: lookup ignoring case, token lists, editing, and refusing what could inject a line.

#include <degitx/http/headers.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace degitx::http {
namespace {

std::vector<std::string> fields(const Headers& headers) {
    std::vector<std::string> out;
    for (const Field field : headers) {
        out.push_back(std::string(field.name) + "=" + std::string(field.value));
    }
    return out;
}

TEST(HeadersTest, AddAndLookUp) {
    Headers headers;
    EXPECT_TRUE(headers.empty());
    ASSERT_TRUE(headers.add("Content-Type", "text/html"));
    ASSERT_TRUE(headers.add("Set-Cookie", "a=1"));
    ASSERT_TRUE(headers.add("set-cookie", "b=2"));
    ASSERT_TRUE(headers.add("X-Empty", ""));
    EXPECT_EQ(headers.size(), 4U);
    EXPECT_EQ(headers.get("CONTENT-TYPE"), "text/html");
    EXPECT_EQ(headers.get("Set-Cookie"), "a=1");
    EXPECT_EQ(headers.get("X-Empty"), "");
    EXPECT_EQ(headers.get("Missing"), std::nullopt);
    EXPECT_TRUE(headers.contains("x-empty"));
    EXPECT_FALSE(headers.contains("Content"));
    EXPECT_EQ(headers.count("SET-COOKIE"), 2U);
    EXPECT_EQ(headers[2].name, "set-cookie");
    EXPECT_EQ(headers[2].value, "b=2");
    EXPECT_EQ(fields(headers), (std::vector<std::string>{"Content-Type=text/html", "Set-Cookie=a=1",
                                                         "set-cookie=b=2", "X-Empty="}));
    static_assert(std::forward_iterator<Headers::Iterator>);
}

TEST(HeadersTest, HasToken) {
    Headers headers;
    ASSERT_TRUE(headers.add("Connection", "keep-alive , Upgrade"));
    ASSERT_TRUE(headers.add("Connection", ",,close"));
    ASSERT_TRUE(headers.add("Transfer-Encoding", "gzip;level=1, chunked"));
    EXPECT_TRUE(headers.has_token("connection", "UPGRADE"));
    EXPECT_TRUE(headers.has_token("Connection", "keep-alive"));
    EXPECT_TRUE(headers.has_token("Connection", "close"));
    EXPECT_FALSE(headers.has_token("Connection", "clos"));
    EXPECT_FALSE(headers.has_token("Connection", ""));
    EXPECT_TRUE(headers.has_token("Transfer-Encoding", "gzip"));
    EXPECT_TRUE(headers.has_token("Transfer-Encoding", "chunked"));
    EXPECT_FALSE(headers.has_token("Upgrade", "websocket"));
}

TEST(HeadersTest, SetAndRemove) {
    Headers headers;
    ASSERT_TRUE(headers.add("A", "1"));
    ASSERT_TRUE(headers.add("B", "2"));
    ASSERT_TRUE(headers.add("a", "3"));
    ASSERT_TRUE(headers.add("C", "4"));
    ASSERT_TRUE(headers.set("A", "new"));
    EXPECT_EQ(fields(headers), (std::vector<std::string>{"A=new", "B=2", "C=4"}));
    ASSERT_TRUE(headers.set("D", "5"));
    EXPECT_EQ(fields(headers), (std::vector<std::string>{"A=new", "B=2", "C=4", "D=5"}));
    ASSERT_TRUE(headers.add("b", "6"));
    EXPECT_EQ(headers.remove("B"), 2U);
    EXPECT_EQ(headers.remove("B"), 0U);
    EXPECT_EQ(fields(headers), (std::vector<std::string>{"A=new", "C=4", "D=5"}));
    headers.clear();
    EXPECT_TRUE(headers.empty());
    EXPECT_FALSE(headers.contains("A"));
}

TEST(HeadersTest, RefusesInvalidNamesAndValues) {
    Headers headers;
    for (const std::string_view name : std::initializer_list<std::string_view>{
             "", "Bad Name", "Bad:Name", "X\r\nY", "Caf\xC3\xA9", "(x)", "a/b",
             std::string_view("X\0", 2)}) {
        const Status status = headers.add(std::string(name), "v");
        ASSERT_FALSE(status.has_value()) << name;
        EXPECT_EQ(status.error().code(), Errc::invalid_argument);
    }
    for (const std::string_view value : std::initializer_list<std::string_view>{
             "a\r\nX-Injected: 1", "a\nb", "a\rb", " leading", "trailing\t",
             std::string_view("a\0b", 3), "\x7F", "\x1B[31m"}) {
        EXPECT_FALSE(headers.add("X", value).has_value()) << value;
        EXPECT_FALSE(headers.set("X", value).has_value()) << value;
    }
    EXPECT_TRUE(headers.empty());
    // Inner whitespace and bytes beyond ASCII (obs-text) are fine.
    EXPECT_TRUE(headers.add("X", "a \t b caf\xC3\xA9").has_value());
    EXPECT_TRUE(headers.add("!#$%&'*+-.^_`|~09azAZ", "v").has_value());
}

TEST(HeadersTest, ValuesMayComeFromTheSameHeaders) {
    Headers headers;
    ASSERT_TRUE(headers.add("Host", "example.com"));
    // Each add() may reallocate the text the argument views.
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(headers.add(*headers.get("Host"), *headers.get("Host")));
    }
    for (const Field field : headers) {
        if (field.name != "Host") {
            EXPECT_EQ(field.name, "example.com");
            EXPECT_EQ(field.value, "example.com");
        }
    }
    ASSERT_TRUE(headers.set("Host", headers[5].value));
    EXPECT_EQ(headers.get("Host"), "example.com");
}

TEST(HeadersTest, EqualityIgnoresTheCaseOfNamesOnly) {
    Headers a;
    Headers b;
    EXPECT_EQ(a, b);
    ASSERT_TRUE(a.add("Content-Type", "text/plain"));
    ASSERT_TRUE(b.add("content-type", "text/plain"));
    EXPECT_EQ(a, b);
    Headers c;
    ASSERT_TRUE(c.add("Content-Type", "TEXT/plain"));
    EXPECT_NE(a, c);
    ASSERT_TRUE(b.add("X", "1"));
    EXPECT_NE(a, b);

    Headers copy = b;
    EXPECT_EQ(copy, b);
    const Headers moved = std::move(copy);
    EXPECT_EQ(moved, b);
}

} // namespace
} // namespace degitx::http
