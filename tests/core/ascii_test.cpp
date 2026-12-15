#include <degitx/core/ascii.hpp>
#include <degitx/core/hash.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace degitx {
namespace {

static_assert(ascii_is_digit('0') && ascii_is_digit('9') && !ascii_is_digit('a'));
static_assert(ascii_is_hex_digit('f') && ascii_is_hex_digit('F') && !ascii_is_hex_digit('g'));
static_assert(ascii_is_space('\v') && ascii_is_space('\f') && !ascii_is_space('\0'));
static_assert(ascii_to_lower('Q') == 'q' && ascii_to_lower('@') == '@' &&
              ascii_to_lower('[') == '[');
static_assert(ascii_to_upper('q') == 'Q' && ascii_to_upper('`') == '`' &&
              ascii_to_upper('{') == '{');
static_assert(iequals("Content-Length", "content-LENGTH"));
static_assert(!iequals("abc", "abd") && !iequals("abc", "ab"));
static_assert(istarts_with("Bearer token", "bearer ") && !istarts_with("Bear", "bearer"));
static_assert(iends_with("archive.TAR.GZ", ".tar.gz") && !iends_with("gz", ".gz"));

TEST(AsciiTest, ClassesMatchTheCLocaleForEveryByte) {
    // The "C" locale classes of <cctype> are the reference; ours are locale-independent.
    for (int i = 0; i < 256; ++i) {
        const char c = static_cast<char>(i);
        const bool ascii = i < 0x80;
        EXPECT_EQ(ascii_is_digit(c), ascii && i >= '0' && i <= '9') << i;
        EXPECT_EQ(ascii_is_alpha(c), ascii && ((i >= 'a' && i <= 'z') || (i >= 'A' && i <= 'Z')))
            << i;
        EXPECT_EQ(ascii_is_alnum(c), ascii_is_alpha(c) || ascii_is_digit(c)) << i;
        EXPECT_EQ(ascii_is_space(c), i == ' ' || (i >= 9 && i <= 13)) << i;
        if (!ascii_is_alpha(c)) {
            EXPECT_EQ(ascii_to_lower(c), c) << i;
            EXPECT_EQ(ascii_to_upper(c), c) << i;
        }
    }
}

TEST(AsciiTest, CaseConversionLeavesNonAsciiBytesAlone) {
    // "Grüße, ÄÖ" in UTF-8: the bytes of ü, ß, Ä, Ö must not change.
    const std::string text = "Gr\xC3\xBC\xC3\x9F"
                             "e, \xC3\x84\xC3\x96";
    EXPECT_EQ(ascii_lower(text), "gr\xC3\xBC\xC3\x9F"
                                 "e, \xC3\x84\xC3\x96");
    EXPECT_EQ(ascii_upper(text), "GR\xC3\xBC\xC3\x9F"
                                 "E, \xC3\x84\xC3\x96");

    std::string in_place = "MiXeD-123";
    ascii_lower_in_place(in_place);
    EXPECT_EQ(in_place, "mixed-123");
    ascii_upper_in_place(in_place);
    EXPECT_EQ(in_place, "MIXED-123");
}

TEST(AsciiTest, IequalsDoesNotFoldNonAscii) {
    EXPECT_FALSE(iequals("\xC3\x84", "\xC3\xA4")); // Ä vs ä: not ASCII letters
    EXPECT_TRUE(iequals("", ""));
    // '@' (0x40) and '`' (0x60) differ only in the case bit but are not letters.
    EXPECT_FALSE(iequals("@", "`"));
    EXPECT_FALSE(iequals("[", "{"));
}

TEST(AsciiTest, CaseInsensitiveHashMatchesIequals) {
    const AsciiCaseInsensitiveHash hash;
    EXPECT_EQ(hash("Content-Type"), hash("content-type"));
    // std::size_t, so the 64-bit hash is truncated on 32-bit targets.
    EXPECT_EQ(hash("Content-Type"), static_cast<std::size_t>(hash_bytes("content-type")));
    EXPECT_NE(hash("Content-Type"), hash("Content-Length"));
    EXPECT_EQ(hash(""), static_cast<std::size_t>(hash_bytes("")));

    // Longer than one 64-byte chunk, differing in case in both chunks.
    std::string upper(150, 'A');
    std::string lower(150, 'a');
    upper[3] = 'x';
    lower[3] = 'X';
    upper[140] = 'Z';
    lower[140] = 'z';
    EXPECT_EQ(hash(upper), hash(lower));
    lower[149] = 'b';
    EXPECT_NE(hash(upper), hash(lower));
    // Chunk boundary: 64 vs 65 characters hash differently.
    EXPECT_NE(hash(std::string(64, 'a')), hash(std::string(65, 'a')));
}

TEST(AsciiTest, CaseInsensitiveUnorderedMapWithHeterogeneousLookup) {
    std::unordered_map<std::string, int, AsciiCaseInsensitiveHash, AsciiCaseInsensitiveEqual>
        headers;
    headers.emplace("Content-Length", 1);
    headers.emplace("content-length", 2); // same key
    headers.emplace("Host", 3);
    EXPECT_EQ(headers.size(), 2U);
    EXPECT_EQ(headers.at("CONTENT-LENGTH"), 1);
    const std::string_view key = "hOsT";
    ASSERT_NE(headers.find(key), headers.end()); // no temporary std::string
    EXPECT_EQ(headers.find(key)->second, 3);

    std::unordered_set<std::string_view, AsciiCaseInsensitiveHash, AsciiCaseInsensitiveEqual> set{
        "gzip", "GZIP", "deflate"};
    EXPECT_EQ(set.size(), 2U);
}

} // namespace
} // namespace degitx
