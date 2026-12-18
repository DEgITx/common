// IpAddress: parsing (RFC 4291 text forms), formatting (RFC 5952), predicates, order, hashing.
// Ordering is checked at run time only (see CLAUDE.md, clang-cl and defaulted <=>).

#include <degitx/net/ip_address.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace degitx::net {
namespace {

using Bytes16 = std::array<std::uint8_t, 16>;

constexpr Bytes16 kDocumentation = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

static_assert(IpAddress().is_v4());
static_assert(IpAddress().is_unspecified());
static_assert(IpAddress::v4(0x7f000001).v4_value() == 0x7f000001);
static_assert(IpAddress::loopback(IpFamily::v4).is_loopback());
static_assert(IpAddress::loopback(IpFamily::v6).is_loopback());
static_assert(IpAddress::any(IpFamily::v6).is_unspecified());
static_assert(IpAddress::v4(8, 8, 8, 8).is_public());
static_assert(IpAddress::v4(10, 1, 2, 3).to_v6().is_v4_mapped());
static_assert(IpAddress::v4(10, 1, 2, 3).to_v6().unmapped() == IpAddress::v4(10, 1, 2, 3));

IpAddress parsed(std::string_view text) {
    Result<IpAddress> address = IpAddress::parse(text);
    EXPECT_TRUE(address.has_value()) << text;
    return address.value_or(IpAddress());
}

TEST(IpAddressTest, ParsesIpv4) {
    EXPECT_EQ(parsed("0.0.0.0"), IpAddress());
    EXPECT_EQ(parsed("127.0.0.1"), IpAddress::v4(127, 0, 0, 1));
    EXPECT_EQ(parsed("255.255.255.255"), IpAddress::v4(0xFFFFFFFF));
    EXPECT_EQ(parsed("192.168.10.200").v4_value(), 0xC0A80AC8U);
}

TEST(IpAddressTest, RejectsMalformedIpv4) {
    for (const std::string_view text :
         {"",         "1",         "1.2.3",     "1.2.3.4.5",  "256.0.0.1", "1.2.3.256", "01.2.3.4",
          "1.2.3.04", "1..2.3",    ".1.2.3",    "1.2.3.",     "1.2.3.4 ",  " 1.2.3.4",  "1.2.3.-4",
          "1.2.3.+4", "0x1.2.3.4", "1.2.3.4%1", "1234.1.1.1", "a.b.c.d",   "1.2.3.4/24"}) {
        const Result<IpAddress> address = IpAddress::parse(text);
        ASSERT_FALSE(address.has_value()) << text;
        EXPECT_EQ(address.error(), Errc::parse_error);
    }
}

TEST(IpAddressTest, ParsesIpv6Forms) {
    const IpAddress documentation = IpAddress::v6(kDocumentation);
    EXPECT_EQ(parsed("2001:db8::1"), documentation);
    EXPECT_EQ(parsed("2001:DB8:0:0:0:0:0:1"), documentation);
    EXPECT_EQ(parsed("2001:0db8:0000:0000:0000:0000:0000:0001"), documentation);
    EXPECT_EQ(parsed("2001:db8:0::0:1"), documentation);
    EXPECT_EQ(parsed("::"), IpAddress::any(IpFamily::v6));
    EXPECT_EQ(parsed("::1"), IpAddress::loopback(IpFamily::v6));
    EXPECT_EQ(parsed("1::"), IpAddress::v6({0, 1}));
    // "::" may stand for a single zero group.
    EXPECT_EQ(parsed("1:2:3:4:5:6:7::"), IpAddress::v6({0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7}));
    EXPECT_EQ(parsed("::2:3:4:5:6:7:8"),
              IpAddress::v6({0, 0, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0, 8}));
    // Dotted-quad tails.
    EXPECT_EQ(parsed("::ffff:192.0.2.1"), IpAddress::v4(192, 0, 2, 1).to_v6());
    EXPECT_EQ(parsed("::192.0.2.1"),
              IpAddress::v6({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 192, 0, 2, 1}));
    EXPECT_EQ(parsed("1:2:3:4:5:6:1.2.3.4"),
              IpAddress::v6({0, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0, 6, 1, 2, 3, 4}));
    EXPECT_EQ(parsed("64:ff9b::192.0.2.33"),
              IpAddress::v6({0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0, 192, 0, 2, 33}));
}

TEST(IpAddressTest, ParsesNumericZones) {
    const IpAddress address = parsed("fe80::1%3");
    EXPECT_TRUE(address.is_link_local());
    EXPECT_EQ(address.scope_id(), 3U);
    EXPECT_EQ(parsed("fe80::1%4294967295").scope_id(), 4294967295U);
    EXPECT_NE(parsed("fe80::1%3"), parsed("fe80::1"));
}

TEST(IpAddressTest, RejectsMalformedIpv6) {
    for (const std::string_view text : {":",
                                        ":::",
                                        "1:",
                                        ":1",
                                        "1::2::3",
                                        "1:2:3:4:5:6:7:8:9",
                                        "1:2:3:4:5:6:7",
                                        "12345::",
                                        "1:2:3:4:5:6:7:8::",
                                        "::1:2:3:4:5:6:7:8",
                                        "g::",
                                        "1:2:3:4:5:6:7:1.2.3.4",
                                        "::1.2.3.4:1",
                                        "::1.2.3",
                                        "::01.2.3.4",
                                        "::256.1.1.1",
                                        "1.2.3.4::",
                                        "[::1]",
                                        "::1 ",
                                        "fe80::1%",
                                        "fe80::1%eth0",
                                        "fe80::1%01",
                                        "fe80::1%4294967296",
                                        "fe80::1%-1",
                                        "::%1%2",
                                        "1:2:3:4:5:6:7:8%",
                                        "2001:db8:::1",
                                        "::ffff:1.2.3.4.5"}) {
        const Result<IpAddress> address = IpAddress::parse(text);
        EXPECT_FALSE(address.has_value()) << text << " -> " << address->to_string();
    }
}

TEST(IpAddressTest, FormatsIpv6AsRfc5952) {
    const std::vector<std::pair<std::string_view, std::string_view>> cases = {
        {"2001:0db8:0000:0000:0000:0000:0000:0001", "2001:db8::1"},
        {"2001:DB8::A", "2001:db8::a"},
        {"0:0:0:0:0:0:0:0", "::"},
        {"0:0:0:0:0:0:0:1", "::1"},
        {"1:0:0:0:0:0:0:0", "1::"},
        // One zero group is not shortened.
        {"2001:db8:0:1:1:1:1:1", "2001:db8:0:1:1:1:1:1"},
        // The longest run wins; the first of equal runs.
        {"2001:0:0:1:0:0:0:1", "2001:0:0:1::1"},
        {"2001:db8:0:0:1:0:0:1", "2001:db8::1:0:0:1"},
        {"::ffff:1.2.3.4", "::ffff:1.2.3.4"},
        {"::ffff:0:0", "::ffff:0.0.0.0"},
        {"::1.2.3.4", "::102:304"},
        {"fe80::1%7", "fe80::1%7"},
        {"ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff", "ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"},
    };
    for (const auto& [input, expected] : cases) {
        EXPECT_EQ(parsed(input).to_string(), expected) << input;
    }
    EXPECT_EQ(std::format("{}", IpAddress::v4(10, 0, 0, 1)), "10.0.0.1");
    EXPECT_EQ(std::format("[{:>8}]", IpAddress::v4(1, 2, 3, 4)), "[ 1.2.3.4]");
}

TEST(IpAddressTest, TextRoundTrips) {
    const std::vector<IpAddress> addresses = {
        IpAddress(),
        IpAddress::v4(255, 255, 255, 255),
        IpAddress::v6(kDocumentation),
        IpAddress::v6(kDocumentation, 42),
        IpAddress::v4(8, 8, 4, 4).to_v6(),
        IpAddress::any(IpFamily::v6),
        IpAddress::v6({0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2}),
        IpAddress::v6({1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}),
    };
    for (const IpAddress& address : addresses) {
        EXPECT_EQ(parsed(address.to_string()), address) << address.to_string();
    }
    std::string appended = "address=";
    IpAddress::v4(1, 2, 3, 4).append_to(appended);
    EXPECT_EQ(appended, "address=1.2.3.4");
}

TEST(IpAddressTest, Bytes) {
    const IpAddress v4 = IpAddress::v4(1, 2, 3, 4);
    ASSERT_EQ(v4.bytes().size(), 4U);
    EXPECT_EQ(v4.bytes()[3], std::byte{4});
    EXPECT_EQ(IpAddress::v6(kDocumentation).bytes().size(), 16U);

    const std::array<std::byte, 4> four = {std::byte{10}, std::byte{0}, std::byte{0}, std::byte{7}};
    EXPECT_EQ(IpAddress::from_bytes(four).value(), IpAddress::v4(10, 0, 0, 7));
    std::array<std::byte, 16> sixteen{};
    sixteen[15] = std::byte{1};
    EXPECT_EQ(IpAddress::from_bytes(sixteen).value(), IpAddress::loopback(IpFamily::v6));
    EXPECT_EQ(IpAddress::from_bytes(std::span(sixteen).first(5)).error(), Errc::invalid_argument);
    EXPECT_EQ(IpAddress::from_bytes({}).error(), Errc::invalid_argument);
    EXPECT_EQ(IpAddress::v6(kDocumentation).v4_value(), 0U);
}

TEST(IpAddressTest, Predicates) {
    EXPECT_TRUE(parsed("127.255.0.1").is_loopback());
    EXPECT_FALSE(parsed("128.0.0.1").is_loopback());
    EXPECT_FALSE(parsed("::2").is_loopback());
    EXPECT_FALSE(IpAddress::v4(127, 0, 0, 1).to_v6().is_loopback()); // mapped is not ::1

    EXPECT_TRUE(parsed("224.0.0.1").is_multicast());
    EXPECT_TRUE(parsed("239.255.255.250").is_multicast());
    EXPECT_FALSE(parsed("240.0.0.1").is_multicast());
    EXPECT_TRUE(parsed("ff02::1").is_multicast());
    EXPECT_FALSE(parsed("fe02::1").is_multicast());

    EXPECT_TRUE(parsed("169.254.1.1").is_link_local());
    EXPECT_FALSE(parsed("169.253.1.1").is_link_local());
    EXPECT_TRUE(parsed("fe80::1").is_link_local());
    EXPECT_TRUE(parsed("febf::1").is_link_local());
    EXPECT_FALSE(parsed("fec0::1").is_link_local());

    for (const std::string_view text :
         {"10.0.0.1", "172.16.0.1", "172.31.255.255", "192.168.0.1", "fc00::1", "fd12:3456::1"}) {
        EXPECT_TRUE(parsed(text).is_private()) << text;
    }
    for (const std::string_view text :
         {"11.0.0.1", "172.15.0.1", "172.32.0.1", "192.169.0.1", "8.8.8.8", "fe80::1", "2001::1"}) {
        EXPECT_FALSE(parsed(text).is_private()) << text;
    }

    for (const std::string_view text : {"8.8.8.8",         "1.1.1.1",        "9.255.255.255",
                                        "11.0.0.0",        "100.63.255.255", "100.128.0.0",
                                        "126.255.255.255", "128.0.0.0",      "172.15.255.255",
                                        "172.32.0.0",      "192.0.1.0",      "192.0.3.0",
                                        "192.167.255.255", "192.169.0.0",    "198.17.255.255",
                                        "198.20.0.0",      "198.51.99.255",  "203.0.114.0",
                                        "223.255.255.255", "2000::",         "2001:4860:4860::8888",
                                        "2001:db7::1",     "2001:db9::1",    "2001:2:1::1",
                                        "3ffe::1",         "3fff:1000::1",   "::ffff:8.8.8.8"}) {
        EXPECT_TRUE(parsed(text).is_public()) << text;
    }
    for (const std::string_view text : {"0.0.0.0",       "0.1.2.3",          "10.0.0.1",
                                        "100.64.0.1",    "100.127.255.255",  "127.0.0.1",
                                        "169.254.1.1",   "172.16.0.1",       "172.31.255.255",
                                        "192.0.0.8",     "192.0.2.1",        "192.168.0.1",
                                        "198.18.0.1",    "198.19.255.255",   "198.51.100.1",
                                        "203.0.113.1",   "224.0.0.1",        "239.255.255.255",
                                        "240.0.0.1",     "255.255.255.255",  "::",
                                        "::1",           "64:ff9b::808:808", "100::1",
                                        "1fff::1",       "2001:db8::1",      "2001:2::1",
                                        "3fff::1",       "3fff:fff::1",      "4000::1",
                                        "fc00::1",       "fd12:3456::1",     "fe80::1",
                                        "fec0::1",       "ff02::1",          "::ffff:10.0.0.1",
                                        "::ffff:0.0.0.0"}) {
        EXPECT_FALSE(parsed(text).is_public()) << text;
    }

    EXPECT_TRUE(parsed("::ffff:10.0.0.1").is_v4_mapped());
    EXPECT_FALSE(parsed("::fffe:10.0.0.1").is_v4_mapped());
    EXPECT_FALSE(parsed("10.0.0.1").is_v4_mapped());
    EXPECT_EQ(parsed("::ffff:10.0.0.1").unmapped(), parsed("10.0.0.1"));
    EXPECT_EQ(parsed("2001:db8::1").unmapped(), parsed("2001:db8::1"));
    EXPECT_EQ(parsed("2001:db8::1").to_v6(), parsed("2001:db8::1"));
}

TEST(IpAddressTest, OrdersIpv4BeforeIpv6ThenByBytesThenZone) {
    std::vector<IpAddress> addresses = {parsed("::1"),      parsed("10.0.0.2"), parsed("fe80::1%2"),
                                        parsed("10.0.0.1"), parsed("fe80::1"),  parsed("::")};
    std::ranges::sort(addresses);
    std::vector<std::string> texts;
    for (const IpAddress& address : addresses) {
        texts.push_back(address.to_string());
    }
    EXPECT_EQ(texts, (std::vector<std::string>{"10.0.0.1", "10.0.0.2", "::", "::1", "fe80::1",
                                               "fe80::1%2"}));
    EXPECT_LT(IpAddress::v4(255, 255, 255, 255), IpAddress::any(IpFamily::v6));
}

TEST(IpAddressTest, HashesByValue) {
    const Hash<IpAddress> hash;
    EXPECT_EQ(hash(parsed("2001:db8::1")), hash(IpAddress::v6(kDocumentation)));
    EXPECT_NE(hash(IpAddress()), hash(IpAddress::any(IpFamily::v6)));
    EXPECT_NE(hash(parsed("fe80::1")), hash(parsed("fe80::1%1")));
    const std::unordered_set<IpAddress> set = {parsed("1.2.3.4"), parsed("1.2.3.4"), parsed("::1")};
    EXPECT_EQ(set.size(), 2U);
}

} // namespace
} // namespace degitx::net
