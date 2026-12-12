#include <degitx/core/hash.hpp>
#include <degitx/core/parse.hpp>

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

namespace degitx {
namespace {

static_assert(ParsableInteger<int> && ParsableInteger<std::uint64_t>);
static_assert(ParsableInteger<signed char> && ParsableInteger<unsigned char>);
static_assert(!ParsableInteger<bool> && !ParsableInteger<char> && !ParsableInteger<wchar_t>);
static_assert(!ParsableInteger<char8_t> && !ParsableInteger<char32_t> && !ParsableInteger<double>);
static_assert(std::is_same_v<decltype(parse_int<const int>("1")), Result<int>>);

template <class T>
T value_of(Result<T> result) {
    EXPECT_TRUE(result.has_value()) << (result.has_value() ? "" : result.error().message());
    return result.value_or(T{});
}

template <class T>
Errc error_of(const Result<T>& result) {
    EXPECT_FALSE(result.has_value());
    return result.has_value() ? Errc::unknown : result.error().code();
}

TEST(ParseIntTest, AcceptsWholeDecimalNumbers) {
    EXPECT_EQ(value_of(parse_int<int>("0")), 0);
    EXPECT_EQ(value_of(parse_int<int>("-0")), 0);
    EXPECT_EQ(value_of(parse_int<int>("42")), 42);
    EXPECT_EQ(value_of(parse_int<int>("+42")), 42);
    EXPECT_EQ(value_of(parse_int<int>("-42")), -42);
    EXPECT_EQ(value_of(parse_int<int>("007")), 7);
    EXPECT_EQ(value_of(parse_int<std::int64_t>("-9223372036854775808")),
              std::numeric_limits<std::int64_t>::min());
    EXPECT_EQ(value_of(parse_int<std::int64_t>("9223372036854775807")),
              std::numeric_limits<std::int64_t>::max());
    EXPECT_EQ(value_of(parse_int<std::uint64_t>("18446744073709551615")),
              std::numeric_limits<std::uint64_t>::max());
    EXPECT_EQ(value_of(parse_int<std::int8_t>("-128")), -128);
    EXPECT_EQ(value_of(parse_int<std::uint8_t>("255")), 255);
}

TEST(ParseIntTest, OtherBases) {
    EXPECT_EQ(value_of(parse_int<std::uint32_t>("ff", 16)), 255U);
    EXPECT_EQ(value_of(parse_int<std::uint32_t>("FF", 16)), 255U);
    EXPECT_EQ(value_of(parse_int<int>("-101", 2)), -5);
    EXPECT_EQ(value_of(parse_int<int>("zz", 36)), 1295);
    EXPECT_EQ(error_of(parse_int<int>("0x10", 16)), Errc::parse_error); // no prefix
    EXPECT_EQ(error_of(parse_int<int>("2", 2)), Errc::parse_error);
}

TEST(ParseIntTest, RejectsAnythingButANumber) {
    for (const std::string_view text : {"", "+", "-", "+-1", "-+1", "--1", "++1", " 1", "1 ", "1x",
                                        "x1", "1.0", "1e3", "0x10", "\xD9\xA1", "1_000", "1,000"}) {
        EXPECT_EQ(error_of(parse_int<int>(text)), Errc::parse_error) << text;
    }
    EXPECT_EQ(error_of(parse_int<unsigned>("-1")), Errc::parse_error);
    EXPECT_EQ(error_of(parse_int<unsigned>("-0")), Errc::parse_error);
}

TEST(ParseIntTest, OverflowIsOutOfRangeButSyntaxErrorsWin) {
    EXPECT_EQ(error_of(parse_int<std::int8_t>("128")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_int<std::int8_t>("-129")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_int<std::uint8_t>("256")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_int<std::uint64_t>("18446744073709551616")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_int<std::int64_t>("99999999999999999999999999")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_int<std::int64_t>("99999999999999999999999999x")), Errc::parse_error);
}

TEST(ParseDoubleTest, AcceptsDecimalForms) {
    EXPECT_EQ(value_of(parse_double("0")), 0.0);
    EXPECT_EQ(value_of(parse_double("1.5")), 1.5);
    EXPECT_EQ(value_of(parse_double("+1.25")), 1.25);
    EXPECT_EQ(value_of(parse_double("-2e-3")), -2e-3);
    EXPECT_EQ(value_of(parse_double("1E+10")), 1e10);
    EXPECT_EQ(value_of(parse_double(".5")), 0.5);
    EXPECT_EQ(value_of(parse_double("5.")), 5.0);
    EXPECT_EQ(value_of(parse_double("0.1")), 0.1);
    EXPECT_EQ(value_of(parse_double("123456789012345678901234567890")),
              123456789012345678901234567890.0);
    EXPECT_EQ(value_of(parse_double("000123.4500e-2")), 1.2345);
    EXPECT_TRUE(std::signbit(value_of(parse_double("-0"))));
    EXPECT_TRUE(std::signbit(value_of(parse_double("-0.000e5"))));
}

TEST(ParseDoubleTest, RoundsCorrectlyAtTheLimits) {
    EXPECT_EQ(value_of(parse_double("1.7976931348623157e308")), std::numeric_limits<double>::max());
    EXPECT_EQ(value_of(parse_double("2.2250738585072014e-308")),
              std::numeric_limits<double>::min());
    EXPECT_EQ(value_of(parse_double("4.9406564584124654e-324")),
              std::numeric_limits<double>::denorm_min());
    EXPECT_EQ(value_of(parse_double("3e-324")), std::numeric_limits<double>::denorm_min());
    // Halfway between 1 and the next double rounds to even (1); just above rounds up.
    EXPECT_EQ(value_of(parse_double("1.00000000000000011102230246251565404236316680908203125")),
              1.0);
    EXPECT_EQ(value_of(parse_double("1.00000000000000011102230246251565404236316680908203126")),
              std::nextafter(1.0, 2.0));
}

TEST(ParseDoubleTest, UnderflowRoundsToZeroOverflowIsAnError) {
    EXPECT_EQ(value_of(parse_double("1e-400")), 0.0);
    EXPECT_TRUE(std::signbit(value_of(parse_double("-1e-400"))));
    EXPECT_EQ(value_of(parse_double("2e-324")), 0.0); // below half of denorm_min
    EXPECT_EQ(value_of(parse_double("1e-99999999999999999999")), 0.0);
    EXPECT_EQ(value_of(parse_double("0e99999999999999999999")), 0.0);
    EXPECT_EQ(error_of(parse_double("1e309")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_double("-1.8e308")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_double("1e99999999999999999999")), Errc::out_of_range);
    EXPECT_EQ(error_of(parse_double("0.001e312")), Errc::out_of_range);
}

TEST(ParseDoubleTest, InfinityAndNan) {
    EXPECT_EQ(value_of(parse_double("inf")), std::numeric_limits<double>::infinity());
    EXPECT_EQ(value_of(parse_double("-Infinity")), -std::numeric_limits<double>::infinity());
    EXPECT_EQ(value_of(parse_double("+INF")), std::numeric_limits<double>::infinity());
    EXPECT_TRUE(std::isnan(value_of(parse_double("NaN"))));
    EXPECT_TRUE(std::signbit(value_of(parse_double("-nan"))));
    for (const std::string_view text : {"in", "infinit", "infinityy", "nan(1)", "nana", "-"}) {
        EXPECT_EQ(error_of(parse_double(text)), Errc::parse_error) << text;
    }
}

TEST(ParseDoubleTest, RejectsMalformedText) {
    for (const std::string_view text :
         {"",   "+",  "-",     ".",   "-.",  "e5",  ".e5",   "1e",    "1e+", "1e-", "1.2.3",
          " 1", "1 ", "0x1p3", "1,5", "--1", "+-1", "1e5.0", "1e5e5", "1f",  "1d",  "1..2"}) {
        EXPECT_EQ(error_of(parse_double(text)), Errc::parse_error) << text;
    }
}

TEST(ParseDoubleTest, LongInputs) {
    // Longer than the stack buffer of the strtod path.
    std::string tiny = "0." + std::string(300, '0') + "1";
    EXPECT_EQ(value_of(parse_double(tiny)), 1e-301);
    std::string digits = "1" + std::string(500, '0') + "e-490";
    EXPECT_EQ(value_of(parse_double(digits)), 1e10);
}

TEST(ParseDoubleTest, ShortestToCharsRoundTrips) {
    std::uint64_t state = 1;
    std::array<char, 64> buffer{};
    for (int i = 0; i < 20000; ++i) {
        state = hash_mix(state + 0x9e3779b97f4a7c15ULL);
        const double value = std::bit_cast<double>(state);
        if (!std::isfinite(value)) {
            continue;
        }
        const auto [end, error] =
            std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        ASSERT_EQ(error, std::errc{});
        const std::string_view text(buffer.data(), static_cast<std::size_t>(end - buffer.data()));
        const Result<double> parsed = parse_double(text);
        ASSERT_TRUE(parsed.has_value()) << text;
        ASSERT_EQ(std::bit_cast<std::uint64_t>(*parsed), state) << text;
    }
}

TEST(ParseDoubleTest, IgnoresTheCLocale) {
    const char* const previous = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = previous != nullptr ? previous : "C";
    bool switched = false;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "de-DE", "German"}) {
        if (std::setlocale(LC_NUMERIC, name) != nullptr) {
            switched = true;
            break;
        }
    }
    if (!switched) {
        GTEST_SKIP() << "no locale with a decimal comma is installed";
    }
    const Result<double> dot = parse_double("1.5");
    const Result<double> comma = parse_double("1,5");
    std::setlocale(LC_NUMERIC, saved.c_str());
    EXPECT_EQ(value_of(dot), 1.5);
    EXPECT_EQ(error_of(comma), Errc::parse_error);
}

} // namespace
} // namespace degitx
