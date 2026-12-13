// Endpoint and HostPort: text forms and value semantics.

#include <degitx/net/endpoint.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace degitx::net {
namespace {

Endpoint parsed(std::string_view text) {
    Result<Endpoint> endpoint = Endpoint::parse(text);
    EXPECT_TRUE(endpoint.has_value()) << text;
    return endpoint.value_or(Endpoint{});
}

TEST(EndpointTest, ParsesAndFormats) {
    EXPECT_EQ(parsed("127.0.0.1:80"), (Endpoint{IpAddress::v4(127, 0, 0, 1), 80}));
    EXPECT_EQ(parsed("0.0.0.0:0"), Endpoint{});
    EXPECT_EQ(parsed("[::1]:65535"), (Endpoint{IpAddress::loopback(IpFamily::v6), 65535}));
    EXPECT_EQ(parsed("[fe80::1%2]:8080").address.scope_id(), 2U);
    EXPECT_EQ(parsed("[::ffff:1.2.3.4]:1").address, IpAddress::v4(1, 2, 3, 4).to_v6());

    for (const std::string_view text : {"127.0.0.1:80", "[::1]:443", "[2001:db8::1]:1",
                                        "[fe80::1%2]:8080", "0.0.0.0:0", "[::ffff:1.2.3.4]:53"}) {
        EXPECT_EQ(parsed(text).to_string(), text);
    }
    EXPECT_EQ(std::format("{}", Endpoint{IpAddress::v4(10, 0, 0, 1), 8080}), "10.0.0.1:8080");
    std::string out = "to ";
    Endpoint{IpAddress::loopback(IpFamily::v6), 1}.append_to(out);
    EXPECT_EQ(out, "to [::1]:1");
}

TEST(EndpointTest, RejectsMalformedText) {
    for (const std::string_view text : {"",
                                        "127.0.0.1",
                                        "127.0.0.1:",
                                        ":80",
                                        "127.0.0.1:65536",
                                        "127.0.0.1:080",
                                        "127.0.0.1:-1",
                                        "127.0.0.1:+1",
                                        "127.0.0.1:8a",
                                        "127.0.0.1: 80",
                                        "::1:80",
                                        "[::1]",
                                        "[::1]:",
                                        "[::1]80",
                                        "[1.2.3.4]:80",
                                        "[::1:80",
                                        "::1]:80",
                                        "host:80",
                                        "[host]:80",
                                        "1.2.3.4:123456",
                                        "[::1]:80:"}) {
        const Result<Endpoint> endpoint = Endpoint::parse(text);
        ASSERT_FALSE(endpoint.has_value()) << text;
        EXPECT_EQ(endpoint.error(), Errc::parse_error);
    }
}

TEST(EndpointTest, ComparesAndHashes) {
    std::vector<Endpoint> endpoints = {parsed("[::1]:1"), parsed("10.0.0.1:9"),
                                       parsed("10.0.0.1:8"), parsed("9.0.0.1:100")};
    std::ranges::sort(endpoints);
    EXPECT_EQ(endpoints.front(), parsed("9.0.0.1:100"));
    EXPECT_EQ(endpoints[1], parsed("10.0.0.1:8"));
    EXPECT_EQ(endpoints.back(), parsed("[::1]:1"));

    const Hash<Endpoint> hash;
    EXPECT_EQ(hash(parsed("1.2.3.4:5")), hash(Endpoint{IpAddress::v4(1, 2, 3, 4), 5}));
    EXPECT_NE(hash(parsed("1.2.3.4:5")), hash(parsed("1.2.3.4:6")));
    const std::unordered_set<Endpoint> set = {parsed("1.2.3.4:5"), parsed("1.2.3.4:5"),
                                              parsed("[::1]:5")};
    EXPECT_EQ(set.size(), 2U);
}

TEST(HostPortTest, Splits) {
    const auto split = [](std::string_view text) {
        Result<HostPort> result = split_host_port(text);
        EXPECT_TRUE(result.has_value()) << text;
        return result.value_or(HostPort{});
    };
    EXPECT_EQ(split("example.com:443").host, "example.com");
    EXPECT_EQ(split("example.com:443").port, 443);
    EXPECT_EQ(split("10.0.0.1:0").host, "10.0.0.1");
    EXPECT_EQ(split("[::1]:8080").host, "::1");
    EXPECT_EQ(split("[fe80::1%eth0]:1").host, "fe80::1%eth0");
    EXPECT_EQ(split("[example.com]:1").host, "example.com");

    for (const std::string_view text : {"", "example.com", "example.com:", ":443", "::1:80",
                                        "[]:80", "[::1]", "host:99999", "host:0x10", "a:b:80"}) {
        const Result<HostPort> result = split_host_port(text);
        ASSERT_FALSE(result.has_value()) << text;
        EXPECT_EQ(result.error(), Errc::parse_error);
    }
}

} // namespace
} // namespace degitx::net
