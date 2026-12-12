#include <degitx/core/encoding.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace degitx {
namespace {

std::string text_of(const Result<std::vector<std::byte>>& result) {
    EXPECT_TRUE(result.has_value()) << (result.has_value() ? "" : result.error().message());
    if (!result.has_value()) {
        return {};
    }
    return {reinterpret_cast<const char*>(result->data()), result->size()};
}

std::string error_text(const Result<std::vector<std::byte>>& result) {
    EXPECT_FALSE(result.has_value());
    return result.has_value() ? std::string() : result.error().message();
}

TEST(HexTest, EncodesBothCases) {
    EXPECT_EQ(hex_encode(""), "");
    EXPECT_EQ(hex_encode(std::string_view("\x00\x01\x7f\x80\xff", 5)), "00017f80ff");
    EXPECT_EQ(hex_encode(std::string_view("\xab\xcd", 2), HexCase::upper), "ABCD");
    const std::array<std::byte, 2> data{std::byte{0xde}, std::byte{0xad}};
    EXPECT_EQ(hex_encode(data), "dead");
}

TEST(HexTest, DecodesEitherCase) {
    EXPECT_EQ(text_of(hex_decode("")), "");
    EXPECT_EQ(text_of(hex_decode("00017f80ff")), std::string_view("\x00\x01\x7f\x80\xff", 5));
    EXPECT_EQ(text_of(hex_decode("aBcD")), "\xab\xcd");
}

TEST(HexTest, RejectsMalformedInput) {
    EXPECT_EQ(error_text(hex_decode("abc")), "odd hex length 3");
    EXPECT_EQ(error_text(hex_decode("0g")), "invalid hex character at offset 1");
    EXPECT_EQ(error_text(hex_decode("00 1")), "invalid hex character at offset 2");
    EXPECT_EQ(error_text(hex_decode("x0")), "invalid hex character at offset 0");
    EXPECT_EQ(hex_decode("zz").error().code(), Errc::parse_error);
    // Every byte that is not a hex digit is rejected.
    for (int c = 0; c < 256; ++c) {
        const char ch = static_cast<char>(c);
        const bool digit =
            (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        const std::string text{'0', ch};
        EXPECT_EQ(hex_decode(text).has_value(), digit) << c;
    }
}

TEST(HexTest, DecodeToAFixedBuffer) {
    std::array<std::byte, 4> key{};
    ASSERT_TRUE(hex_decode_to("01020304", key).has_value());
    EXPECT_EQ(key[3], std::byte{4});
    EXPECT_EQ(hex_decode_to("010203", key).error().code(), Errc::invalid_argument);
    EXPECT_EQ(hex_decode_to("0102030405", key).error().code(), Errc::invalid_argument);
    EXPECT_EQ(hex_decode_to("0102030g", key).error().code(), Errc::parse_error);
}

// RFC 4648 §10 test vectors.
struct Vector {
    std::string_view plain;
    std::string_view encoded;
};
constexpr Vector kRfcVectors[] = {
    {"", ""},
    {"f", "Zg=="},
    {"fo", "Zm8="},
    {"foo", "Zm9v"},
    {"foob", "Zm9vYg=="},
    {"fooba", "Zm9vYmE="},
    {"foobar", "Zm9vYmFy"},
};

TEST(Base64Test, Rfc4648Vectors) {
    for (const Vector& v : kRfcVectors) {
        EXPECT_EQ(base64_encode(v.plain), v.encoded);
        EXPECT_EQ(text_of(base64_decode(v.encoded)), v.plain) << v.encoded;
        // Padding is optional when decoding.
        const std::string unpadded(v.encoded.substr(0, v.encoded.find('=')));
        EXPECT_EQ(text_of(base64_decode(unpadded)), v.plain) << unpadded;
        EXPECT_EQ(base64url_encode(v.plain), unpadded);
        EXPECT_EQ(text_of(base64url_decode(unpadded)), v.plain);
        EXPECT_EQ(text_of(base64url_decode(v.encoded)), v.plain);
    }
}

TEST(Base64Test, AlphabetsDifferOnlyInTwoCharacters) {
    const std::string_view data("\xfb\xff\xbf", 3);
    EXPECT_EQ(base64_encode(data), "+/+/");
    EXPECT_EQ(base64url_encode(data), "-_-_");
    EXPECT_EQ(text_of(base64_decode("+/+/")), data);
    EXPECT_EQ(text_of(base64url_decode("-_-_")), data);
    EXPECT_EQ(error_text(base64_decode("-_-_")), "invalid base64 character at offset 0");
    EXPECT_EQ(error_text(base64url_decode("+/+/")), "invalid base64url character at offset 0");
}

TEST(Base64Test, RoundTripsEveryLengthAndByte) {
    std::string data;
    for (int i = 0; i < 300; ++i) {
        EXPECT_EQ(text_of(base64_decode(base64_encode(data))), data) << i;
        EXPECT_EQ(text_of(base64url_decode(base64url_encode(data))), data) << i;
        EXPECT_EQ(base64_encode(data).size(), (data.size() + 2) / 3 * 4);
        data.push_back(static_cast<char>((i * 151) & 0xFF));
    }
}

TEST(Base64Test, RejectsMalformedInput) {
    EXPECT_EQ(error_text(base64_decode("Zm9v YmFy")), "invalid base64 character at offset 4");
    EXPECT_EQ(error_text(base64_decode("Zm9vYmFy\n")), "invalid base64 character at offset 8");
    EXPECT_EQ(error_text(base64_decode("Z")), "invalid base64 length 1");
    EXPECT_EQ(error_text(base64_decode("Zm9vY")), "invalid base64 length 5");
    EXPECT_EQ(error_text(base64_decode("Zg=")), "incomplete base64 padding");
    EXPECT_EQ(error_text(base64_decode("=")), "incomplete base64 padding");
    EXPECT_EQ(error_text(base64_decode("Zg===")), "incomplete base64 padding");
    EXPECT_EQ(error_text(base64_decode("Z===")), "invalid base64 character at offset 1");
    EXPECT_EQ(error_text(base64_decode("====")), "invalid base64 character at offset 0");
    EXPECT_EQ(error_text(base64_decode("Zg==Zg==")), "invalid base64 character at offset 2");
    EXPECT_EQ(error_text(base64_decode("Zm=v")), "invalid base64 character at offset 2");
    EXPECT_EQ(error_text(base64_decode("Zm9\x80")), "invalid base64 character at offset 3");
}

TEST(Base64Test, RejectsNonZeroTrailingBits) {
    // "Zg==" is the only encoding of "f"; "Zh==" sets bits that do not belong to any byte.
    EXPECT_EQ(error_text(base64_decode("Zh==")), "non-zero trailing bits at offset 1 in base64");
    EXPECT_EQ(error_text(base64_decode("Zm9=")), "non-zero trailing bits at offset 2 in base64");
    EXPECT_EQ(error_text(base64url_decode("Zh")),
              "non-zero trailing bits at offset 1 in base64url");
    EXPECT_TRUE(base64_decode("Zm8=").has_value());
}

} // namespace
} // namespace degitx
