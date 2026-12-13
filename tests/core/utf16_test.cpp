#include <degitx/core/utf16.hpp>

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace degitx {
namespace {

TEST(Utf16Test, RoundTrips) {
    // ASCII, two-byte, three-byte and four-byte (surrogate pair) code points.
    const std::string text = "a\xD0\x9F\xE2\x82\xAC\xF0\x9F\x98\x80z";
    const Result<std::u16string> wide = utf8_to_utf16(text);
    ASSERT_TRUE(wide);
    EXPECT_EQ(*wide, (std::u16string{u'a', 0x041F, 0x20AC, 0xD83D, 0xDE00, u'z'}));
    const Result<std::string> back = utf16_to_utf8(*wide);
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, text);
    EXPECT_EQ(utf8_to_utf16("").value(), u"");
    EXPECT_EQ(utf16_to_utf8(u"").value(), "");
    // Boundaries: U+FFFF and U+10000, U+10FFFF.
    EXPECT_EQ(utf8_to_utf16("\xEF\xBF\xBF\xF0\x90\x80\x80\xF4\x8F\xBF\xBF").value(),
              (std::u16string{0xFFFF, 0xD800, 0xDC00, 0xDBFF, 0xDFFF}));
}

TEST(Utf16Test, StrictConversionsReportTheOffset) {
    const Result<std::u16string> bad_utf8 = utf8_to_utf16("ab\xC0\xAF");
    ASSERT_FALSE(bad_utf8);
    EXPECT_EQ(bad_utf8.error().code(), Errc::invalid_argument);
    EXPECT_EQ(bad_utf8.error().message(), "invalid UTF-8 at byte 2");
    // Encoded surrogates are not UTF-8.
    EXPECT_FALSE(utf8_to_utf16("\xED\xA0\x80"));

    const std::u16string lone_high{u'x', 0xD800, u'y'};
    const Result<std::string> bad_utf16 = utf16_to_utf8(lone_high);
    ASSERT_FALSE(bad_utf16);
    EXPECT_EQ(bad_utf16.error().message(), "unpaired UTF-16 surrogate at unit 1");
    EXPECT_FALSE(utf16_to_utf8(std::u16string{0xDC00}));       // low first
    EXPECT_FALSE(utf16_to_utf8(std::u16string{u'a', 0xD800})); // high at the end
}

TEST(Utf16Test, LossyReplacesUnpairedSurrogates) {
    EXPECT_EQ(utf16_to_utf8_lossy(std::u16string{u'x', 0xD800, u'y', 0xDC00}),
              "x\xEF\xBF\xBDy\xEF\xBF\xBD");
    EXPECT_EQ(utf16_to_utf8_lossy(std::u16string{0xD83D, 0xDE00}), "\xF0\x9F\x98\x80");
}

} // namespace
} // namespace degitx
