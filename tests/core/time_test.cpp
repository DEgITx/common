#include <degitx/core/hash.hpp>
#include <degitx/core/time.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx {
namespace {

using std::chrono::microseconds;
using std::chrono::seconds;

static_assert(detail::days_from_civil(1970, 1, 1) == 0);
static_assert(detail::days_from_civil(2000, 3, 1) == 11017);
static_assert(detail::days_from_civil(1969, 12, 31) == -1);
static_assert(detail::is_leap_year(2000) && !detail::is_leap_year(1900) &&
              detail::is_leap_year(2024));
static_assert(to_date_time(UtcTime{}) == UtcDateTime{});
static_assert(to_date_time(UtcTime{microseconds{-1}}).year == 1969);

UtcTime at(std::int32_t year, unsigned month, unsigned day, unsigned hour = 0, unsigned minute = 0,
           unsigned second = 0, std::uint32_t microsecond = 0) {
    const Result<UtcTime> time = make_utc_time(year, month, day, hour, minute, second, microsecond);
    EXPECT_TRUE(time.has_value());
    return time.value_or(UtcTime{});
}

template <class F>
UtcTime parsed(F parse, std::string_view text) {
    const Result<UtcTime> time = parse(text);
    EXPECT_TRUE(time.has_value()) << text;
    return time.value_or(UtcTime{microseconds{-1}});
}

template <class F>
bool rejects(F parse, std::string_view text) {
    const Result<UtcTime> time = parse(text);
    return !time.has_value() && time.error().code() == Errc::parse_error;
}

TEST(TimeTest, CivilConversionRoundTripsOverMillenniums) {
    // Every day from about 770 BC to 10,000 AD: fields round-trip and weekdays advance by one.
    // The epoch's weekday (Thursday) is checked by a static_assert; from there, one step a day.
    std::uint8_t previous_weekday =
        to_date_time(UtcTime{microseconds{-1'000'001 * 86'400'000'000}}).weekday;
    for (std::int64_t days = -1'000'000; days <= 3'000'000; ++days) {
        const UtcTime time{microseconds{days * 86'400'000'000}};
        const UtcDateTime t = to_date_time(time);
        ASSERT_EQ(detail::days_from_civil(t.year, t.month, t.day), days);
        ASSERT_EQ(t.weekday, (previous_weekday + 1) % 7) << days;
        previous_weekday = t.weekday;
        ASSERT_TRUE(t.hour == 0 && t.minute == 0 && t.second == 0 && t.microsecond == 0);
    }
}

TEST(TimeTest, BrokenDownFields) {
    const UtcDateTime t = to_date_time(at(2024, 2, 29, 13, 5, 9, 250'000));
    EXPECT_EQ(t, (UtcDateTime{.year = 2024,
                              .month = 2,
                              .day = 29,
                              .hour = 13,
                              .minute = 5,
                              .second = 9,
                              .weekday = 4,
                              .microsecond = 250'000}));
    const UtcDateTime before = to_date_time(UtcTime{microseconds{-1}});
    EXPECT_EQ(before, (UtcDateTime{.year = 1969,
                                   .month = 12,
                                   .day = 31,
                                   .hour = 23,
                                   .minute = 59,
                                   .second = 59,
                                   .weekday = 3,
                                   .microsecond = 999'999}));
}

TEST(TimeTest, MakeUtcTimeValidatesFields) {
    EXPECT_EQ(at(1970, 1, 1), UtcTime{});
    EXPECT_EQ(at(2000, 2, 29).time_since_epoch(), seconds{951782400});
    EXPECT_EQ(make_utc_time(1900, 2, 29).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2023, 2, 29).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 4, 31).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 0, 1).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 13, 1).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 1, 0).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 1, 1, 24).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 1, 1, 0, 60).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 1, 1, 0, 0, 60).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(2024, 1, 1, 0, 0, 0, 1'000'000).error().code(), Errc::invalid_argument);
    EXPECT_EQ(make_utc_time(100001, 1, 1).error().code(), Errc::invalid_argument);
    EXPECT_TRUE(make_utc_time(-100000, 1, 1).has_value());
}

TEST(TimeTest, FormatRfc3339) {
    EXPECT_EQ(format_rfc3339(UtcTime{}), "1970-01-01T00:00:00Z");
    EXPECT_EQ(format_rfc3339(at(2024, 2, 29, 13, 5, 9, 250'000)), "2024-02-29T13:05:09.250Z");
    EXPECT_EQ(format_rfc3339(at(2024, 2, 29, 13, 5, 9, 1)), "2024-02-29T13:05:09.000001Z");
    EXPECT_EQ(format_rfc3339(at(2024, 2, 29, 13, 5, 9, 123'456)), "2024-02-29T13:05:09.123456Z");
    EXPECT_EQ(format_rfc3339(UtcTime{microseconds{-1}}), "1969-12-31T23:59:59.999999Z");
    EXPECT_EQ(format_rfc3339(at(0, 1, 1)), "0000-01-01T00:00:00Z");
    EXPECT_EQ(format_rfc3339(at(9999, 12, 31, 23, 59, 59)), "9999-12-31T23:59:59Z");
    // Outside RFC 3339: ISO 8601 expanded years.
    EXPECT_EQ(format_rfc3339(at(10000, 1, 1)), "+10000-01-01T00:00:00Z");
    EXPECT_EQ(format_rfc3339(at(-1, 1, 1)), "-0001-01-01T00:00:00Z");

    std::string out = "ts=";
    append_rfc3339(out, UtcTime{});
    EXPECT_EQ(out, "ts=1970-01-01T00:00:00Z");
}

TEST(TimeTest, ParseRfc3339Examples) {
    // RFC 3339 §5.8.
    EXPECT_EQ(parsed(parse_rfc3339, "1985-04-12T23:20:50.52Z"),
              at(1985, 4, 12, 23, 20, 50, 520'000));
    EXPECT_EQ(parsed(parse_rfc3339, "1996-12-19T16:39:57-08:00"), at(1996, 12, 20, 0, 39, 57));
    EXPECT_EQ(parsed(parse_rfc3339, "1990-12-31T23:59:60Z"), at(1991, 1, 1));
    EXPECT_EQ(parsed(parse_rfc3339, "1990-12-31T15:59:60-08:00"), at(1991, 1, 1));
    EXPECT_EQ(parsed(parse_rfc3339, "1937-01-01T12:00:27.87+00:20"),
              at(1937, 1, 1, 11, 40, 27, 870'000));
    // Case and separator variants, unknown offset, long fractions (truncated).
    EXPECT_EQ(parsed(parse_rfc3339, "1985-04-12t23:20:50z"), at(1985, 4, 12, 23, 20, 50));
    EXPECT_EQ(parsed(parse_rfc3339, "1985-04-12 23:20:50Z"), at(1985, 4, 12, 23, 20, 50));
    EXPECT_EQ(parsed(parse_rfc3339, "1985-04-12T23:20:50-00:00"), at(1985, 4, 12, 23, 20, 50));
    EXPECT_EQ(parsed(parse_rfc3339, "1985-04-12T23:20:50.1234567899Z"),
              at(1985, 4, 12, 23, 20, 50, 123'456));
    EXPECT_EQ(parsed(parse_rfc3339, "0000-01-01T00:00:00+23:59"), at(-1, 12, 31, 0, 1));
}

TEST(TimeTest, ParseRfc3339RejectsInvalidText) {
    for (const std::string_view text : {
             "",
             "1985-04-12T23:20:50",       // no zone
             "1985-04-12T23:20Z",         // no seconds
             "1985-4-12T23:20:50Z",       // one-digit month
             "1985-04-12T23:20:50.Z",     // empty fraction
             "1985-04-12T23:20:50+0100",  // offset without colon
             "1985-04-12T23:20:50+01",    //
             "1985-04-12T23:20:50+24:00", // offset hour
             "1985-04-12T23:20:50+01:60", // offset minute
             "1985-02-30T00:00:00Z",      // no such day
             "1985-13-01T00:00:00Z",      //
             "1985-04-12T24:00:00Z",      // hour
             "1985-04-12T23:60:00Z",      // minute
             "1985-04-12T23:59:61Z",      // second
             "1985-04-12T23:20:50ZZ",     // trailing text
             "1985-04-12T23:20:50Z ",     //
             " 1985-04-12T23:20:50Z",     //
             "1985-04-12_23:20:50Z",      // separator
             "+1985-04-12T23:20:50Z",     // expanded years are not RFC 3339
         }) {
        EXPECT_TRUE(rejects(parse_rfc3339, text)) << text;
    }
}

TEST(TimeTest, Rfc3339RoundTrips) {
    std::uint64_t state = 7;
    const std::int64_t min = at(0, 1, 1).time_since_epoch().count();
    const std::int64_t max = at(9999, 12, 31, 23, 59, 59, 999'999).time_since_epoch().count();
    for (int i = 0; i < 10000; ++i) {
        state = hash_mix(state + 1);
        const auto span = static_cast<std::uint64_t>(max - min);
        auto micros = min + static_cast<std::int64_t>(state % span);
        if (i % 3 == 0) {
            micros -= micros % 1'000'000; // whole seconds
        } else if (i % 3 == 1) {
            micros -= micros % 1000; // milliseconds
        }
        const UtcTime time{microseconds{micros}};
        const std::string text = format_rfc3339(time);
        ASSERT_EQ(parsed(parse_rfc3339, text), time) << text;
    }
}

TEST(TimeTest, HttpDates) {
    // RFC 9110 §5.6.7: the same instant in all three forms.
    const UtcTime expected = at(1994, 11, 6, 8, 49, 37);
    EXPECT_EQ(parsed(parse_http_date, "Sun, 06 Nov 1994 08:49:37 GMT"), expected);
    EXPECT_EQ(parsed(parse_http_date, "Sunday, 06-Nov-94 08:49:37 GMT"), expected);
    EXPECT_EQ(parsed(parse_http_date, "Sun Nov  6 08:49:37 1994"), expected);
    EXPECT_EQ(parsed(parse_http_date, "Sun Nov 16 08:49:37 1994"), at(1994, 11, 16, 8, 49, 37));
    EXPECT_EQ(parsed(parse_http_date, "Thursday, 01-Jan-49 00:00:00 GMT"), at(2049, 1, 1));
    EXPECT_EQ(parsed(parse_http_date, "Friday, 01-Jan-50 00:00:00 GMT"), at(1950, 1, 1));

    EXPECT_EQ(format_http_date(expected), "Sun, 06 Nov 1994 08:49:37 GMT");
    EXPECT_EQ(format_http_date(UtcTime{microseconds{999'999}}), "Thu, 01 Jan 1970 00:00:00 GMT");
    EXPECT_EQ(format_http_date(at(2024, 2, 29, 23, 59, 59)), "Thu, 29 Feb 2024 23:59:59 GMT");
}

TEST(TimeTest, HttpDatesAreStrict) {
    for (const std::string_view text : {
             "",
             "sun, 06 Nov 1994 08:49:37 GMT",  // case-sensitive
             "Sun, 06 nov 1994 08:49:37 GMT",  //
             "Sun, 6 Nov 1994 08:49:37 GMT",   // two-digit day
             "Sun, 06 Nov 94 08:49:37 GMT",    // four-digit year
             "Sun, 06 Nov 1994 08:49:37 UTC",  // only GMT
             "Sun, 06 Nov 1994 08:49:37",      //
             "Sun, 06 Nov 1994 08:49:37 GMT ", //
             "Sun,  06 Nov 1994 08:49:37 GMT", //
             "Sux, 06 Nov 1994 08:49:37 GMT",  // day name
             "Sun, 30 Feb 1994 08:49:37 GMT",  // no such day
             "Sun, 06 Nov 1994 24:49:37 GMT",  //
             "Sun, 06-Nov-94 08:49:37 GMT",    // short day name in rfc850
             "Sunday, 06-Nov-1994 08:49:37 GMT",
             "Sun Nov 6 08:49:37 1994", // asctime day is padded to two characters
             "Sun Nov  6 08:49:37 94",  //
         }) {
        EXPECT_TRUE(rejects(parse_http_date, text)) << text;
    }
}

TEST(TimeTest, RssDatesRfc822Style) {
    const UtcTime t = at(2006, 1, 2, 22, 4, 5);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 15:04:05 -0700"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 22:04:05 GMT"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 2 Jan 2006 22:04:05 +0000"), t);
    EXPECT_EQ(parsed(parse_rss_date, "monday, 02 JANUARY 2006 22:04:05 UT"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon,02 Jan 2006 22:04:05 Z"), t);
    EXPECT_EQ(parsed(parse_rss_date, "  Mon,  02  Jan  2006  22:04:05  UTC  "), t);
    EXPECT_EQ(parsed(parse_rss_date, "02 Jan 2006 22:04:05"), t); // no zone: UTC
    EXPECT_EQ(parsed(parse_rss_date, "02-Jan-2006 22:04:05 GMT"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 17:04:05 EST"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 14:04:05 PST"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 15:04:05 MST"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 22:04:05 A"), t);   // military: UTC
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 22:04:05 XYZ"), t); // unknown: UTC
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 23:04:05 +01:00"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 23:04:05 +01"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 2006 22:04:05 +0000 (UTC)"), t);
    EXPECT_EQ(parsed(parse_rss_date, "Mon, 02 Jan 06 22:04:05 GMT"), t); // two-digit year
    EXPECT_EQ(parsed(parse_rss_date, "Sat, 07 Sep 02 00:00:01 GMT"), at(2002, 9, 7, 0, 0, 1));
    EXPECT_EQ(parsed(parse_rss_date, "Wed, 07 Sep 99 00:00:01 GMT"), at(1999, 9, 7, 0, 0, 1));
    EXPECT_EQ(parsed(parse_rss_date, "2 Sept 2006 7:05 GMT"), at(2006, 9, 2, 7, 5));
    EXPECT_EQ(parsed(parse_rss_date, "Tue, 10 Jun 2003"), at(2003, 6, 10)); // no time
    EXPECT_EQ(parsed(parse_rss_date, "Tue, 10 Jun 2003 04:00:00.5 GMT"),
              at(2003, 6, 10, 4, 0, 0, 500'000));
}

TEST(TimeTest, RssDatesIsoStyle) {
    const UtcTime t = at(2006, 1, 2, 22, 4, 5);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02T22:04:05Z"), t);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02T15:04:05-07:00"), t);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02T15:04:05-0700"), t);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02 22:04:05"), t);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02 22:04:05 UTC"), t);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02T22:04:05.000Z"), t);
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02T22:04Z"), at(2006, 1, 2, 22, 4));
    EXPECT_EQ(parsed(parse_rss_date, "2006-01-02"), at(2006, 1, 2));
}

TEST(TimeTest, RssDatesRejectGarbage) {
    for (const std::string_view text : {
             "",
             "   ",
             "yesterday",
             "Mon, 32 Jan 2006 22:04:05 GMT", // no such day
             "Mon, 29 Feb 2006 22:04:05 GMT", //
             "Foo, 02 Jan 2006 22:04:05 GMT", // day name
             "Mo, 02 Jan 2006 22:04:05 GMT",  // too short to be a name
             "Mon, 02 Jix 2006 22:04:05 GMT", // month name
             "Mon, 02 Jan 2006 25:04:05 GMT", // hour
             "Mon, 02 Jan 2006 22:4:05 GMT",  // one-digit minute
             "Mon, 02 Jan 2006 22:04:05 +2400",
             "Mon, 02 Jan 2006 22:04:05 +01:6",
             "Mon, 02 Jan 2006 22:04:05 GMT (unclosed",
             "Mon, 02 Jan 2006 22:04:05 GMT trailing",
             "Mon, 02 Jan 20066 22:04:05 GMT",
             "Mon, 02 Jan 2006x",
             "2006-13-02T22:04:05Z",
             "2006-01-02T22Z",
             "2006-01-02X22:04:05Z",
             "2006-01-02T22:04:05Z extra",
         }) {
        EXPECT_TRUE(rejects(parse_rss_date, text)) << text;
    }
}

TEST(TimeTest, UtcNowIsCurrent) {
    const UtcTime now = utc_now();
    EXPECT_GT(now, at(2024, 1, 1));
    EXPECT_LT(now, at(2200, 1, 1));
}

} // namespace
} // namespace degitx
