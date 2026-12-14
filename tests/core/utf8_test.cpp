#include <degitx/core/utf8.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace degitx {
namespace {

using namespace std::string_view_literals;

constexpr std::string_view kFffd = "\xEF\xBF\xBD";

static_assert(utf8_decode("A").code_point == U'A');
static_assert(utf8_decode("\xE2\x82\xAC").code_point == U'€');
static_assert(utf8_decode("\xF0\x9F\x98\x80").size == 4);
static_assert(!utf8_decode("\xC0\x80").valid);
static_assert(utf8_truncate("a\xE2\x82\xAC", 3) == "a");

std::string encode(char32_t code_point) {
    std::string out;
    EXPECT_TRUE(utf8_append(out, code_point)) << static_cast<std::uint32_t>(code_point);
    return out;
}

// The code points (or U+FFFD for errors) of a decoding loop.
std::vector<char32_t> decode_all(std::string_view text) {
    std::vector<char32_t> result;
    while (!text.empty()) {
        const Utf8Decoded decoded = utf8_decode(text);
        EXPECT_GE(decoded.size, 1U);
        result.push_back(decoded.code_point);
        text.remove_prefix(decoded.size);
    }
    return result;
}

TEST(Utf8Test, DecodesBoundaryCodePoints) {
    struct Case {
        std::string_view bytes;
        char32_t code_point;
    };
    const Case cases[] = {
        {"\x00"sv, 0x0},
        {"\x7F", 0x7F},
        {"\xC2\x80", 0x80},
        {"\xDF\xBF", 0x7FF},
        {"\xE0\xA0\x80", 0x800},
        {"\xED\x9F\xBF", 0xD7FF},
        {"\xEE\x80\x80", 0xE000},
        {"\xEF\xBF\xBF", 0xFFFF},
        {"\xF0\x90\x80\x80", 0x10000},
        {"\xF4\x8F\xBF\xBF", 0x10FFFF},
    };
    for (const Case& c : cases) {
        const Utf8Decoded decoded = utf8_decode(c.bytes);
        EXPECT_TRUE(decoded.valid) << static_cast<std::uint32_t>(c.code_point);
        EXPECT_EQ(decoded.code_point, c.code_point);
        EXPECT_EQ(decoded.size, c.bytes.size());
        EXPECT_EQ(encode(c.code_point), c.bytes);
        EXPECT_TRUE(utf8_is_valid(c.bytes));
    }
}

TEST(Utf8Test, RejectsIllFormedSequencesByMaximalSubpart) {
    struct Case {
        std::string_view bytes;
        std::uint8_t size; // length of the maximal subpart
    };
    const Case cases[] = {
        {"\x80", 1},             // stray continuation byte
        {"\xBF\x80", 1},         //
        {"\xC0\x80", 1},         // overlong U+0000
        {"\xC1\xBF", 1},         // overlong U+007F
        {"\xE0\x80\x80", 1},     // overlong 3-byte: E0 needs A0..BF
        {"\xE0\x9F\xBF", 1},     //
        {"\xED\xA0\x80", 1},     // surrogate U+D800: ED needs 80..9F
        {"\xED\xBF\xBF", 1},     // surrogate U+DFFF
        {"\xF0\x80\x80\x80", 1}, // overlong 4-byte: F0 needs 90..BF
        {"\xF4\x90\x80\x80", 1}, // U+110000: F4 needs 80..8F
        {"\xF5\x80\x80\x80", 1}, // lead bytes F5..FF never occur
        {"\xFF", 1},             //
        {"\xC2", 1},             // truncated at the end of input
        {"\xE2\x82", 2},         //
        {"\xF0\x9F\x98", 3},     //
        {"\xE2\x82x", 2},        // interrupted by an ASCII byte
        {"\xF0\x9F\xC2\x80", 2}, // interrupted by a new lead byte
    };
    for (const Case& c : cases) {
        const Utf8Decoded decoded = utf8_decode(c.bytes);
        EXPECT_FALSE(decoded.valid) << testing::PrintToString(c.bytes);
        EXPECT_EQ(decoded.code_point, kReplacementCharacter);
        EXPECT_EQ(decoded.size, c.size) << testing::PrintToString(c.bytes);
        EXPECT_FALSE(utf8_is_valid(c.bytes));
    }
    EXPECT_EQ(utf8_decode("").size, 0U);
    EXPECT_FALSE(utf8_decode("").valid);
}

TEST(Utf8Test, SubstitutionMatchesUnicodeTable3_8) {
    // Unicode §3.9, Table 3-8: 61 F1 80 80 E1 80 C2 62 80 63 80 BF 64.
    const std::string_view text = "\x61\xF1\x80\x80\xE1\x80\xC2\x62\x80\x63\x80\xBF\x64";
    const std::vector<char32_t> expected = {U'a',   0xFFFD, 0xFFFD, 0xFFFD, U'b',
                                            0xFFFD, U'c',   0xFFFD, 0xFFFD, U'd'};
    EXPECT_EQ(decode_all(text), expected);
    EXPECT_EQ(utf8_sanitize(text), std::string("a") + std::string(kFffd) + std::string(kFffd) +
                                       std::string(kFffd) + "b" + std::string(kFffd) + "c" +
                                       std::string(kFffd) + std::string(kFffd) + "d");
    EXPECT_EQ(utf8_valid_prefix(text), 1U);
}

TEST(Utf8Test, EncodeDecodeRoundTripsEveryScalarValue) {
    std::array<char, kUtf8MaxSequenceSize> buffer{};
    for (char32_t cp = 0; cp <= 0x10FFFF + 16; ++cp) {
        const std::size_t size = utf8_encode(cp, buffer);
        if (!is_unicode_scalar(cp)) {
            ASSERT_EQ(size, 0U) << static_cast<std::uint32_t>(cp);
            continue;
        }
        const std::size_t expected_size = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        ASSERT_EQ(size, expected_size) << static_cast<std::uint32_t>(cp);
        const Utf8Decoded decoded = utf8_decode(std::string_view(buffer.data(), size));
        ASSERT_TRUE(decoded.valid) << static_cast<std::uint32_t>(cp);
        ASSERT_EQ(decoded.code_point, cp);
        ASSERT_EQ(decoded.size, size);
    }
    std::string out = "x";
    EXPECT_FALSE(utf8_append(out, 0xD800));
    EXPECT_FALSE(utf8_append(out, 0x110000));
    EXPECT_EQ(out, "x");
}

TEST(Utf8Test, ValidityOfAllTwoAndThreeByteSequencesMatchesReencoding) {
    // A sequence is valid exactly when it decodes completely and is the shortest encoding of
    // its code point: this rejects every overlong form, surrogate and truncation.
    std::array<char, kUtf8MaxSequenceSize> buffer{};
    const auto check = [&](std::string_view bytes) {
        const Utf8Decoded decoded = utf8_decode(bytes);
        const bool complete = decoded.valid && decoded.size == bytes.size();
        const std::size_t size = complete ? utf8_encode(decoded.code_point, buffer) : 0;
        const bool reference = complete && std::string_view(buffer.data(), size) == bytes;
        ASSERT_EQ(complete, reference) << testing::PrintToString(bytes);
        // A lead byte >= C0 cannot stand alone, so the text is valid exactly as one sequence.
        ASSERT_EQ(utf8_is_valid(bytes), reference) << testing::PrintToString(bytes);
    };
    std::array<char, 3> bytes{};
    for (int b0 = 0xC0; b0 <= 0xFF; ++b0) {
        for (int b1 = 0; b1 <= 0xFF; ++b1) {
            bytes[0] = static_cast<char>(b0);
            bytes[1] = static_cast<char>(b1);
            check(std::string_view(bytes.data(), 2));
            if (b0 >= 0xE0 && b0 <= 0xEF) {
                for (int b2 = 0x70; b2 <= 0xC0; ++b2) { // around the continuation range
                    bytes[2] = static_cast<char>(b2);
                    check(std::string_view(bytes.data(), 3));
                }
            }
        }
    }
}

TEST(Utf8Test, ValidPrefixAcrossTheAsciiFastPath) {
    for (std::size_t position = 0; position < 40; ++position) {
        std::string text(40, 'a');
        text[position] = '\xFF';
        EXPECT_EQ(utf8_valid_prefix(text), position);
        EXPECT_FALSE(utf8_is_valid(text));
        // A valid multibyte sequence at the same place keeps the text valid.
        text.replace(position, 1, "\xD0\x96"); // U+0416
        EXPECT_TRUE(utf8_is_valid(text)) << position;
    }
    EXPECT_TRUE(utf8_is_valid(""));
    EXPECT_EQ(utf8_valid_prefix("abc\xE2\x82"), 3U); // truncated at the end
}

TEST(Utf8Test, SanitizeKeepsValidTextAndAppends) {
    const std::string_view valid = "Gr\xC3\xBC\xC3\x9F"
                                   "e \xF0\x9F\x98\x80";
    EXPECT_EQ(utf8_sanitize(valid), valid);
    EXPECT_EQ(utf8_sanitize(""), "");
    EXPECT_EQ(utf8_sanitize("\xFF"), kFffd);
    EXPECT_EQ(utf8_sanitize("a\xE2\x82"), std::string("a") + std::string(kFffd));

    std::string out = "log: ";
    utf8_append_sanitized(out, "x\xC0y");
    EXPECT_EQ(out, std::string("log: x") + std::string(kFffd) + "y");
    EXPECT_TRUE(utf8_is_valid(out));
}

TEST(Utf8Test, TruncateNeverSplitsACodePoint) {
    const std::string_view text = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80"; // a é € 😀 (1+2+3+4)
    const std::size_t boundaries[] = {0, 1, 3, 6, 10};
    for (std::size_t max = 0; max <= text.size() + 1; ++max) {
        const std::string_view cut = utf8_truncate(text, max);
        EXPECT_LE(cut.size(), max);
        EXPECT_TRUE(utf8_is_valid(cut)) << max;
        std::size_t expected = 0;
        for (const std::size_t boundary : boundaries) {
            if (boundary <= max) {
                expected = boundary;
            }
        }
        EXPECT_EQ(cut.size(), expected) << max;
    }
    // Invalid text: at most three bytes are dropped beyond the limit.
    EXPECT_EQ(utf8_truncate("\x80\x80\x80\x80\x80\x80", 5).size(), 2U);
}

// Feeds `text` split at every position into two pieces, and byte by byte; the verdict must be
// that of utf8_is_valid.
void expect_streamed(std::string_view text) {
    const bool expected = utf8_is_valid(text);
    for (std::size_t split = 0; split <= text.size(); ++split) {
        Utf8Validator validator;
        const bool first = validator.feed(text.substr(0, split));
        const bool second = first && validator.feed(text.substr(split));
        EXPECT_EQ(second && validator.complete(), expected) << "split at " << split;
    }
    Utf8Validator bytes;
    bool ok = true;
    for (const char c : text) {
        ok = ok && bytes.feed(std::string_view(&c, 1));
    }
    EXPECT_EQ(ok && bytes.complete(), expected);
}

TEST(Utf8ValidatorTest, AnySplitGivesTheWholeTextsVerdict) {
    for (const std::string_view text :
         {"", "ascii only", "\xC3\xA9t\xC3\xA9", "\xE2\x82\xAC 5", "\xF0\x9F\x98\x80!",
          "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", "a\xF4\x8F\xBF\xBFz",
          // invalid: stray continuation, overlong, surrogate, above U+10FFFF, cut, bad lead
          "a\x80"
          "b",
          "\xC0\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xE2\x82", "\xF0\x9F\x98", "\xFF",
          "\xE2\x82"
          "A",
          "\xF0\x9F\x98\x80\xC3"}) {
        expect_streamed(text);
    }
}

TEST(Utf8ValidatorTest, FailsAsSoonAsThePrefixCannotBeValid) {
    Utf8Validator validator;
    EXPECT_TRUE(validator.feed("ok \xE2")); // a cut euro sign may still complete
    EXPECT_TRUE(validator.valid());
    EXPECT_FALSE(validator.complete());
    EXPECT_TRUE(validator.feed("\x82"));
    EXPECT_FALSE(validator.feed("X")); // not its third byte
    EXPECT_FALSE(validator.valid());
    EXPECT_FALSE(validator.feed("fine")); // stays failed
    validator.reset();
    EXPECT_TRUE(validator.feed("fine"));
    EXPECT_TRUE(validator.complete());

    Utf8Validator early;
    EXPECT_FALSE(early.feed("\xE0\x80")); // overlong: fails at its second byte, not at the end
}

} // namespace
} // namespace degitx
