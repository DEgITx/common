#include <degitx/core/parse.hpp>
#include <degitx/core/random.hpp>
#include <degitx/json/reader.hpp>

#include <gtest/gtest.h>

#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>

namespace degitx::json {
namespace {

using namespace std::string_literals;
using namespace std::string_view_literals;

// Records events as a compact trace: { } [ ] k:name s:text i:1 u:1 d:1.5 b:true null
class Recorder {
public:
    bool on_null() { return add("null"); }
    bool on_bool(bool value) { return add(value ? "b:true" : "b:false"); }
    bool on_int64(std::int64_t value) { return add(std::format("i:{}", value)); }
    bool on_uint64(std::uint64_t value) { return add(std::format("u:{}", value)); }
    bool on_double(double value) { return add(std::format("d:{}", value)); }
    bool on_string(std::string_view value) { return add(std::format("s:{}", value)); }
    bool on_key(std::string_view key) { return add(std::format("k:{}", key)); }
    bool on_begin_object() { return add("{"); }
    bool on_end_object() { return add("}"); }
    bool on_begin_array() { return add("["); }
    bool on_end_array() { return add("]"); }

    std::string trace;
    int stop_after = -1; // stop at the n-th event (0-based)

private:
    bool add(std::string_view event) {
        if (!trace.empty()) {
            trace.push_back(' ');
        }
        trace.append(event);
        return stop_after < 0 || events_++ < stop_after;
    }
    int events_ = 0;
};
static_assert(Handler<Recorder>);

std::string events(std::string_view text, const ParseOptions& options = {}) {
    Recorder recorder;
    const Status status = parse_sax(text, recorder, options);
    if (!status) {
        return "error: " + status.error().message();
    }
    return recorder.trace;
}

// The value of a document that must be a single double.
double double_of(std::string_view text) {
    struct Catcher : Recorder {
        bool on_double(double value) {
            result = value;
            return true;
        }
        double result = -1;
    };
    Catcher catcher;
    EXPECT_TRUE(parse_sax(text, catcher)) << text;
    EXPECT_EQ(catcher.trace, "") << text; // nothing but the double
    return catcher.result;
}

// The error message, or "ok".
std::string error_of(std::string_view text, const ParseOptions& options = {}) {
    Recorder recorder;
    const Status status = parse_sax(text, recorder, options);
    return status ? "ok" : status.error().message();
}

TEST(JsonReaderTest, Structure) {
    EXPECT_EQ(events("null"), "null");
    EXPECT_EQ(events(" \t\r\n true \n"), "b:true");
    EXPECT_EQ(events("\"x\""), "s:x");
    EXPECT_EQ(events("{}"), "{ }");
    EXPECT_EQ(events("[]"), "[ ]");
    EXPECT_EQ(events("[ ]"), "[ ]");
    EXPECT_EQ(events(R"({"a":1,"b":[true,false,null],"c":{"d":"e"},"f":[]})"),
              "{ k:a i:1 k:b [ b:true b:false null ] k:c { k:d s:e } k:f [ ] }");
    EXPECT_EQ(events(" [ 1 , [ 2 , [ ] ] , { } ] "), "[ i:1 [ i:2 [ ] ] { } ]");
    EXPECT_EQ(events(R"({"":""})"), "{ k: s: }");
}

TEST(JsonReaderTest, Integers) {
    EXPECT_EQ(events("0"), "i:0");
    EXPECT_EQ(events("-1"), "i:-1");
    EXPECT_EQ(events("9223372036854775807"), "i:9223372036854775807");
    EXPECT_EQ(events("-9223372036854775808"), "i:-9223372036854775808");
    EXPECT_EQ(events("9223372036854775808"), "u:9223372036854775808");
    EXPECT_EQ(events("18446744073709551615"), "u:18446744073709551615");
    // Beyond the integer types: doubles.
    EXPECT_EQ(double_of("18446744073709551616"), 0x1p64);
    EXPECT_EQ(double_of("-9223372036854775809"), -0x1p63);
    EXPECT_EQ(double_of("123456789012345678901234567890"), 123456789012345678901234567890.0);
    EXPECT_EQ(events("-0"), "d:-0");
}

TEST(JsonReaderTest, Doubles) {
    EXPECT_EQ(events("1.5"), "d:1.5");
    EXPECT_EQ(events("-0.25"), "d:-0.25");
    EXPECT_EQ(events("1e2"), "d:100");
    EXPECT_EQ(events("1E-2"), "d:0.01");
    EXPECT_EQ(events("-1.25e+3"), "d:-1250");
    EXPECT_EQ(events("0.1"), "d:0.1");
    EXPECT_EQ(events("1e-400"), "d:0");
    EXPECT_EQ(events("-1e-400"), "d:-0");
    EXPECT_EQ(events("[1.7976931348623157e308]"), "[ d:1.7976931348623157e+308 ]");
    EXPECT_EQ(error_of("1e400"), "invalid JSON at line 1, column 1: number out of range");
}

TEST(JsonReaderTest, DoublesMatchTheFullConversion) {
    // Random decimals of 1..20 digits with a point and an exponent, so that both the exact fast
    // path (mantissa <= 2^53, |power of ten| <= 22) and the full conversion are exercised.
    Xoshiro256PlusPlus rng(2026);
    for (int i = 0; i < 20000; ++i) {
        const auto length = static_cast<std::size_t>(uniform_int(rng, 1, 20));
        std::string digits;
        for (std::size_t d = 0; d < length; ++d) {
            digits.push_back(static_cast<char>('0' + uniform_below(rng, 10)));
        }
        if (digits.size() > 1 && digits[0] == '0') {
            digits[0] = '1';
        }
        const auto point = static_cast<std::size_t>(uniform_below(rng, length + 1));
        std::string text = bernoulli(rng, 0.5) ? "-" : "";
        text += point == 0 ? "0" : digits.substr(0, point);
        if (point < length) {
            text += "." + digits.substr(point);
        }
        if (bernoulli(rng, 0.5)) {
            text += std::format("e{}", uniform_int(rng, -30, 30));
        }
        if (text.find_first_of(".e") == std::string::npos) {
            text += ".0";
        }
        const Result<double> expected = parse_double(text);
        ASSERT_TRUE(expected) << text;
        ASSERT_EQ(double_of(text), *expected) << text;
    }
}

TEST(JsonReaderTest, InvalidNumbers) {
    EXPECT_EQ(error_of("01"), "invalid JSON at line 1, column 2: leading zeros are not allowed");
    EXPECT_EQ(error_of("-01"), "invalid JSON at line 1, column 3: leading zeros are not allowed");
    EXPECT_EQ(error_of("-"), "invalid JSON at line 1, column 2: expected a digit");
    EXPECT_EQ(error_of("-a"), "invalid JSON at line 1, column 2: expected a digit");
    EXPECT_EQ(error_of("1."),
              "invalid JSON at line 1, column 3: expected a digit after the decimal point");
    EXPECT_EQ(error_of("1e"), "invalid JSON at line 1, column 3: expected a digit in the exponent");
    EXPECT_EQ(error_of("1e+"),
              "invalid JSON at line 1, column 4: expected a digit in the exponent");
    for (const std::string_view text : {".5"sv, "+1"sv, "NaN"sv, "Infinity"sv, "-Infinity"sv}) {
        EXPECT_NE(error_of(text), "ok") << text;
    }
    EXPECT_EQ(error_of("0x10"),
              "invalid JSON at line 1, column 2: unexpected text after the document");
    EXPECT_EQ(error_of("[1x]"), "invalid JSON at line 1, column 3: expected ',' or ']'");
}

TEST(JsonReaderTest, Strings) {
    EXPECT_EQ(events(R"("a\"b\\c\/d\be\ff\ng\rh\ti")"), "s:a\"b\\c/d\be\ff\ng\rh\ti");
    EXPECT_EQ(events(R"("\u0041\u00e9\u20AC")"), "s:A\u00e9\u20ac");
    EXPECT_EQ(events(R"("\ud83d\ude00")"), "s:\U0001F600");
    EXPECT_EQ(events(R"("\u0000")"), "s:"s + '\0');
    EXPECT_EQ(events("\"\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xF0\x9F\x98\x80\""),
              "s:\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xF0\x9F\x98\x80");
    // Long strings exercise the 8-byte scan, with the special byte at every position.
    for (std::size_t at = 0; at < 20; ++at) {
        std::string text(20, 'x');
        text[at] = '\n';
        EXPECT_EQ(
            events("\"" + std::string(text.substr(0, at)) + "\\n" + text.substr(at + 1) + "\""),
            "s:" + text);
        EXPECT_EQ(error_of("\"" + text + "\""),
                  std::format("invalid JSON at line 1, column {}: control character in a string "
                              "(must be escaped)",
                              at + 2));
    }
}

TEST(JsonReaderTest, InvalidStrings) {
    EXPECT_EQ(error_of("\"abc"), "invalid JSON at line 1, column 1: unterminated string");
    EXPECT_EQ(error_of("\"abc\\"), "invalid JSON at line 1, column 1: unterminated string");
    EXPECT_EQ(error_of(R"("a\x")"), "invalid JSON at line 1, column 3: invalid escape sequence");
    EXPECT_EQ(error_of(R"("\u12")"),
              "invalid JSON at line 1, column 2: invalid \\u escape (expected 4 hex digits)");
    EXPECT_EQ(error_of(R"("\u12G4")"),
              "invalid JSON at line 1, column 2: invalid \\u escape (expected 4 hex digits)");
    EXPECT_EQ(error_of(R"("\ud83d")"),
              "invalid JSON at line 1, column 2: unpaired high surrogate in a \\u escape");
    EXPECT_EQ(error_of(R"("\ud83d\u0041")"),
              "invalid JSON at line 1, column 2: unpaired high surrogate in a \\u escape");
    EXPECT_EQ(error_of(R"("x\ude00")"),
              "invalid JSON at line 1, column 3: unpaired low surrogate in a \\u escape");
    EXPECT_EQ(error_of("\"\t\""),
              "invalid JSON at line 1, column 2: control character in a string (must be escaped)");
    EXPECT_EQ(error_of("'x'"), "invalid JSON at line 1, column 1: expected a value");
    // Invalid UTF-8: overlong, encoded surrogate, truncated sequence, stray continuation byte;
    // with and without escapes elsewhere in the string.
    EXPECT_EQ(error_of("\"ab\xC0\x80\""),
              "invalid JSON at line 1, column 4: invalid UTF-8 in a string");
    EXPECT_EQ(error_of("\"\xED\xA0\x80\""),
              "invalid JSON at line 1, column 2: invalid UTF-8 in a string");
    EXPECT_EQ(error_of("\"\xE2\x82\""),
              "invalid JSON at line 1, column 2: invalid UTF-8 in a string");
    EXPECT_EQ(error_of("\"\\n\x80\""),
              "invalid JSON at line 1, column 4: invalid UTF-8 in a string");
    EXPECT_EQ(error_of("\xEF\xBB\xBF{}"),
              "invalid JSON at line 1, column 1: expected a value"); // BOM
}

TEST(JsonReaderTest, LongStringsWithEscapes) {
    // Decoded into a buffer that grows with the string and is reused by the next one; runs
    // between escapes are copied whole, and checked as UTF-8 when they hold non-ASCII bytes.
    std::string source;
    std::string decoded;
    for (int i = 0; i < 300; ++i) {
        source += std::format("run {} \xC3\xA9\\n\\u00e9\\ud83d\\ude00\\\\", i);
        decoded += std::format("run {} \xC3\xA9\n\xC3\xA9\xF0\x9F\x98\x80\\", i);
    }
    const std::string shorter = "a\\tb";
    EXPECT_EQ(events("[\"" + source + "\",\"" + shorter + "\",\"" + source + "\"]"),
              "[ s:" + decoded + " s:a\tb s:" + decoded + " ]");
    // Escapes first and last, nothing between them.
    EXPECT_EQ(events(R"("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n")"),
              "s:" + std::string(20, '\n'));
    // Invalid UTF-8 between and after escapes is still found, at its own position.
    EXPECT_EQ(error_of("\"" + std::string(40, 'a') + "\\n\xC3\\n\""),
              "invalid JSON at line 1, column 44: invalid UTF-8 in a string");
    EXPECT_EQ(error_of("\"\\n" + std::string(40, 'a') + "\xF0\x9F\x98\""),
              "invalid JSON at line 1, column 44: invalid UTF-8 in a string");
}

TEST(JsonReaderTest, StringsWithoutEscapesPointIntoTheInput) {
    struct Views : Recorder {
        bool on_string(std::string_view value) {
            last = value;
            return true;
        }
        std::string_view last;
    };
    const std::string text = R"(["plain text"])";
    Views views;
    ASSERT_TRUE(parse_sax(text, views));
    EXPECT_EQ(views.last, "plain text");
    EXPECT_EQ(views.last.data(), text.data() + 2);
}

TEST(JsonReaderTest, StructureErrorsReportLineAndColumn) {
    EXPECT_EQ(error_of(""), "invalid JSON at line 1, column 1: expected a value");
    EXPECT_EQ(error_of("  \n "), "invalid JSON at line 2, column 2: expected a value");
    EXPECT_EQ(error_of("{\n  \"a\" 1\n}"),
              "invalid JSON at line 2, column 7: expected ':' after the member name");
    EXPECT_EQ(error_of("{\"a\":1,}"),
              "invalid JSON at line 1, column 8: expected a member name in double quotes");
    EXPECT_EQ(error_of("{a:1}"),
              "invalid JSON at line 1, column 2: expected a member name in double quotes");
    EXPECT_EQ(error_of("[1,]"), "invalid JSON at line 1, column 4: expected a value");
    EXPECT_EQ(error_of("[1 2]"), "invalid JSON at line 1, column 4: expected ',' or ']'");
    EXPECT_EQ(error_of("{\"a\":1"), "invalid JSON at line 1, column 7: expected ',' or '}'");
    EXPECT_EQ(error_of("[1"), "invalid JSON at line 1, column 3: expected ',' or ']'");
    EXPECT_EQ(error_of("[1}"), "invalid JSON at line 1, column 3: expected ',' or ']'");
    EXPECT_EQ(error_of("1 2"),
              "invalid JSON at line 1, column 3: unexpected text after the document");
    EXPECT_EQ(error_of("tru"),
              "invalid JSON at line 1, column 1: invalid literal (expected true, false or null)");
    EXPECT_EQ(error_of("nul1"),
              "invalid JSON at line 1, column 1: invalid literal (expected true, false or null)");
    EXPECT_EQ(error_of("truex"),
              "invalid JSON at line 1, column 5: unexpected text after the document");
    EXPECT_EQ(error_of("// c\n1"), "invalid JSON at line 1, column 1: expected a value");
}

TEST(JsonReaderTest, Limits) {
    ParseOptions options;
    options.max_depth = 3;
    EXPECT_EQ(events("[[[1]]]", options), "[ [ [ i:1 ] ] ]");
    EXPECT_EQ(events("[{\"a\":[]}]", options), "[ { k:a [ ] } ]");
    Recorder recorder;
    Status status = parse_sax("[[[[1]]]]", recorder, options);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(status.error().message(),
              "invalid JSON at line 1, column 4: nesting exceeds the depth limit");

    // The parser does not recurse: a very deep document fails cleanly at the default limit.
    const std::string deep(1'000'000, '[');
    status = parse_sax(deep, recorder);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code(), Errc::limit_exceeded);

    options = {};
    options.max_size = 4;
    EXPECT_EQ(events("[12]", options), "[ i:12 ]");
    status = parse_sax("[123]", recorder, options);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code(), Errc::limit_exceeded);
    EXPECT_EQ(status.error().message(), "JSON document of 5 bytes exceeds the limit of 4 bytes");
}

TEST(JsonReaderTest, JsonC) {
    const ParseOptions jsonc = ParseOptions::jsonc();
    const std::string_view config = R"(// settings
{
    /* block
       comment */ "a": 1, // trailing
    "b": [1, 2,],
}
// end)";
    EXPECT_EQ(events(config, jsonc), "{ k:a i:1 k:b [ i:1 i:2 ] }");
    EXPECT_EQ(error_of(config), "invalid JSON at line 1, column 1: expected a value");
    EXPECT_EQ(events("[1,]", jsonc), "[ i:1 ]");
    EXPECT_EQ(events("{\"a\":1,}", jsonc), "{ k:a i:1 }");
    EXPECT_EQ(events("1 // end", jsonc), "i:1");
    EXPECT_EQ(events("1 /**/", jsonc), "i:1");
    // Only one trailing comma, and never an empty element.
    EXPECT_EQ(error_of("[1,,]", jsonc), "invalid JSON at line 1, column 4: expected a value");
    EXPECT_EQ(error_of("[,]", jsonc), "invalid JSON at line 1, column 2: expected a value");
    EXPECT_EQ(error_of("{,}", jsonc),
              "invalid JSON at line 1, column 2: expected a member name in double quotes");
    EXPECT_EQ(error_of("1 /* open", jsonc),
              "invalid JSON at line 1, column 3: unterminated comment");
    EXPECT_EQ(error_of("1 /", jsonc),
              "invalid JSON at line 1, column 3: expected a comment after '/'");
    EXPECT_EQ(error_of("1 /x", jsonc),
              "invalid JSON at line 1, column 3: expected a comment after '/'");
}

TEST(JsonReaderTest, HandlerStops) {
    Recorder recorder;
    recorder.stop_after = 1; // stop at the second event
    Status status = parse_sax("[1, 2, 3]", recorder);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code(), Errc::cancelled);
    EXPECT_EQ(status.error().message(), "JSON parsing stopped by the handler at line 1, column 2");
    EXPECT_EQ(recorder.trace, "[ i:1");

    struct WithReason : Recorder {
        bool on_key(std::string_view key) { return key != "bad"; }
        [[nodiscard]] std::string_view stop_reason() const { return "key \"bad\" is not allowed"; }
    };
    WithReason handler;
    status = parse_sax("{\"ok\": 1,\n \"bad\": 2}", handler);
    ASSERT_FALSE(status);
    EXPECT_EQ(status.error().code(), Errc::parse_error);
    EXPECT_EQ(status.error().message(),
              "invalid JSON at line 2, column 2: key \"bad\" is not allowed");
}

} // namespace
} // namespace degitx::json
