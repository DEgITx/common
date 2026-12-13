// Percent-encoding, form encoding and sanitize().

#include <degitx/url/percent.hpp>
#include <degitx/url/url.hpp>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace degitx::url {
namespace {

TEST(PercentTest, EncodesPerSet) {
    constexpr std::string_view kText = "a b/c?d#e&f=g+h~:@";
    EXPECT_EQ(percent_encode(kText, EncodeSet::unreserved), "a%20b%2Fc%3Fd%23e%26f%3Dg%2Bh~%3A%40");
    EXPECT_EQ(percent_encode(kText, EncodeSet::path_segment), "a%20b%2Fc%3Fd%23e&f=g+h~:@");
    EXPECT_EQ(percent_encode(kText, EncodeSet::path), "a%20b/c%3Fd%23e&f=g+h~:@");
    EXPECT_EQ(percent_encode(kText, EncodeSet::query), "a%20b/c?d%23e&f=g+h~:@");
    EXPECT_EQ(percent_encode(kText, EncodeSet::userinfo), "a%20b%2Fc%3Fd%23e&f=g+h~%3A%40");
    EXPECT_EQ(percent_encode(kText, EncodeSet::form), "a+b%2Fc%3Fd%23e%26f%3Dg%2Bh%7E%3A%40");
    EXPECT_EQ(percent_encode("*-._", EncodeSet::form), "*-._");

    EXPECT_EQ(percent_encode("\xC3\xA9", EncodeSet::path), "%C3%A9");
    EXPECT_EQ(percent_encode(std::string_view("\0\x7F\xFF", 3), EncodeSet::query), "%00%7F%FF");
    EXPECT_EQ(percent_encode("", EncodeSet::path), "");

    std::string out = "/x/";
    percent_encode_to(out, "a b", EncodeSet::path_segment);
    EXPECT_EQ(out, "/x/a%20b");
}

TEST(PercentTest, EncodedTextParses) {
    std::string all;
    for (int c = 0; c < 256; ++c) {
        all += static_cast<char>(c);
    }
    std::string url = "http://";
    percent_encode_to(url, all, EncodeSet::userinfo);
    url += "@h/";
    percent_encode_to(url, all, EncodeSet::path);
    url += '?';
    percent_encode_to(url, all, EncodeSet::query);
    url += '&';
    percent_encode_to(url, all, EncodeSet::form);
    url += '#';
    percent_encode_to(url, all, EncodeSet::query);
    EXPECT_TRUE(Url::parse(url).has_value());
}

TEST(PercentTest, DecodesStrictly) {
    EXPECT_EQ(percent_decode("a%20b%2fc%2F").value(), "a b/c/");
    EXPECT_EQ(percent_decode("a+b").value(), "a+b");
    EXPECT_EQ(percent_decode("%00%ff").value(), std::string("\0\xFF", 2));
    EXPECT_EQ(percent_decode("").value(), "");
    for (const std::string_view bad : {"%", "%4", "%4g", "a%", "%%41", "%G0"}) {
        EXPECT_EQ(percent_decode(bad).error().code(), Errc::parse_error) << bad;
        EXPECT_EQ(form_decode(bad).error().code(), Errc::parse_error) << bad;
    }
    std::string out = "keep";
    EXPECT_FALSE(percent_decode_to(out, "ab%zz").has_value());
    EXPECT_EQ(out, "keep");
    ASSERT_TRUE(percent_decode_to(out, "%21").has_value());
    EXPECT_EQ(out, "keep!");
}

TEST(PercentTest, FormDecodesPlusAsSpace) {
    EXPECT_EQ(form_decode("a+b%2Bc%20d").value(), "a b+c d");
    std::string out = ">";
    ASSERT_TRUE(form_decode_to(out, "+").has_value());
    EXPECT_EQ(out, "> ");
}

TEST(PercentTest, RoundTripsEveryByte) {
    std::string all;
    for (int c = 0; c < 256; ++c) {
        all += static_cast<char>(c);
    }
    for (const EncodeSet set : {EncodeSet::unreserved, EncodeSet::path_segment, EncodeSet::path,
                                EncodeSet::query, EncodeSet::userinfo}) {
        EXPECT_EQ(percent_decode(percent_encode(all, set)).value(), all);
    }
    EXPECT_EQ(form_decode(percent_encode(all, EncodeSet::form)).value(), all);
}

TEST(SanitizeTest, RepairsUrlsFromTheWild) {
    EXPECT_EQ(sanitize(" \thttp://h/a b/\xC3\xBC?x=[1]&y=a|b#f#g \r\n"),
              "http://h/a%20b/%C3%BC?x=%5B1%5D&y=a%7Cb#f%23g");
    EXPECT_EQ(sanitize("http://[::1]:80/a[b]"), "http://[::1]:80/a%5Bb%5D");
    EXPECT_EQ(sanitize("//[::1]/[x]"), "//[::1]/%5Bx%5D");
    EXPECT_EQ(sanitize("/[x]"), "/%5Bx%5D");
    EXPECT_EQ(sanitize("100%"), "100%25");
    EXPECT_EQ(sanitize("%41%4"), "%41%254");
    EXPECT_EQ(sanitize("a\tb\r\nc"), "abc");
    EXPECT_EQ(sanitize("a\\b\"<>^`{}"), "a%5Cb%22%3C%3E%5E%60%7B%7D");
    EXPECT_EQ(sanitize(std::string_view("a\0b\x7F", 4)), "a%00b%7F");
    EXPECT_EQ(sanitize("  \x01 "), "");
    for (const std::string_view valid :
         {"https://user@h:8443/a/b;c?x=1&y#frag", "http://[v7.x]/", "urn:a:b", "?q#f", ""}) {
        EXPECT_EQ(sanitize(valid), valid);
    }
}

TEST(SanitizeTest, ResultParsesAndIsStable) {
    for (const std::string_view text :
         {"http://example.com/news item?id=5&tag=c++ & co#part 2", " https://ex.com/путь ",
          "http://h/a%zz", "http://h/{id}|[x]", "relative/a b#x#y"}) {
        const std::string repaired = sanitize(text);
        EXPECT_TRUE(Url::parse_reference(repaired).has_value()) << repaired;
        EXPECT_EQ(sanitize(repaired), repaired);
    }
}

} // namespace
} // namespace degitx::url
