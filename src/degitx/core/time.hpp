#pragma once

// Wall-clock time in UTC and its text forms.
//
//   UtcTime                     std::chrono::sys_time with microsecond resolution: chrono
//                               arithmetic and comparisons work as usual
//   utc_now()                   the current time (system_clock)
//   to_date_time(t)             broken-down UTC fields (proleptic Gregorian calendar)
//   make_utc_time(...)          from fields, validated
//
//   format_rfc3339 / append_rfc3339    "2024-02-29T13:05:09.250Z" (Internet timestamps, JSON, logs)
//   parse_rfc3339                      strict RFC 3339, any UTC offset
//   format_http_date / parse_http_date "Sun, 06 Nov 1994 08:49:37 GMT" (RFC 9110 §5.6.7)
//   parse_rss_date                     tolerant: RFC 822 / 2822 dates as found in RSS and mail,
//                                      plus ISO 8601 / RFC 3339 variants (Atom, sloppy feeds)
//
// Leap seconds are not counted (POSIX time, like system_clock): a parsed second "60" is the
// first second of the next minute. No time zone database is used: offsets come from the text.
// Parse errors are a bare Errc::parse_error (an invalid field, e.g. February 30, included);
// parsing does not allocate. All functions are pure and thread-safe, except that utc_now() reads
// the system clock.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx {

using UtcTime = std::chrono::sys_time<std::chrono::microseconds>;

[[nodiscard]] DEGITX_API UtcTime utc_now() noexcept;

struct UtcDateTime {
    std::int32_t year = 1970;      // proleptic Gregorian; 0 is 1 BC
    std::uint8_t month = 1;        // 1..12
    std::uint8_t day = 1;          // 1..31
    std::uint8_t hour = 0;         // 0..23
    std::uint8_t minute = 0;       // 0..59
    std::uint8_t second = 0;       // 0..59
    std::uint8_t weekday = 4;      // 0 = Sunday .. 6 = Saturday
    std::uint32_t microsecond = 0; // 0..999999

    friend constexpr bool operator==(const UtcDateTime&, const UtcDateTime&) = default;
};

namespace detail {

// Days since 1970-01-01 of a proleptic Gregorian date and back (H. Hinnant, "chrono-Compatible
// Low-Level Date Algorithms", public domain).
[[nodiscard]] constexpr std::int64_t days_from_civil(std::int64_t year, unsigned month,
                                                     unsigned day) noexcept {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const auto year_of_era = static_cast<unsigned>(year - (era * 400));
    const unsigned day_of_year = (((153 * (month > 2 ? month - 3 : month + 9)) + 2) / 5) + day - 1;
    const unsigned day_of_era =
        (year_of_era * 365) + (year_of_era / 4) - (year_of_era / 100) + day_of_year;
    return (era * 146097) + static_cast<std::int64_t>(day_of_era) - 719468;
}

[[nodiscard]] constexpr bool is_leap_year(std::int64_t year) noexcept {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

[[nodiscard]] constexpr unsigned days_in_month(std::int64_t year, unsigned month) noexcept {
    constexpr unsigned kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && is_leap_year(year) ? 29 : kDays[month - 1];
}

} // namespace detail

[[nodiscard]] constexpr UtcDateTime to_date_time(UtcTime time) noexcept {
    constexpr std::int64_t kMicrosPerDay = 86'400'000'000;
    const std::int64_t micros = time.time_since_epoch().count();
    std::int64_t days = micros / kMicrosPerDay;
    std::int64_t rest = micros % kMicrosPerDay;
    if (rest < 0) {
        --days;
        rest += kMicrosPerDay;
    }
    // civil_from_days (see detail::days_from_civil).
    const std::int64_t shifted = days + 719468;
    const std::int64_t era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    const auto day_of_era = static_cast<unsigned>(shifted - (era * 146097));
    const unsigned year_of_era =
        (day_of_era - (day_of_era / 1460) + (day_of_era / 36524) - (day_of_era / 146096)) / 365;
    const unsigned day_of_year =
        day_of_era - ((365 * year_of_era) + (year_of_era / 4) - (year_of_era / 100));
    const unsigned month_from_march = ((5 * day_of_year) + 2) / 153;
    const unsigned day = day_of_year - (((153 * month_from_march) + 2) / 5) + 1;
    const unsigned month = month_from_march < 10 ? month_from_march + 3 : month_from_march - 9;
    const std::int64_t year =
        static_cast<std::int64_t>(year_of_era) + (era * 400) + (month <= 2 ? 1 : 0);

    UtcDateTime result;
    result.year = static_cast<std::int32_t>(year);
    result.month = static_cast<std::uint8_t>(month);
    result.day = static_cast<std::uint8_t>(day);
    result.hour = static_cast<std::uint8_t>(rest / 3'600'000'000);
    result.minute = static_cast<std::uint8_t>(rest / 60'000'000 % 60);
    result.second = static_cast<std::uint8_t>(rest / 1'000'000 % 60);
    result.microsecond = static_cast<std::uint32_t>(rest % 1'000'000);
    result.weekday = static_cast<std::uint8_t>(days >= -4 ? (days + 4) % 7 : ((days + 5) % 7) + 6);
    return result;
}

// The time of the given UTC fields; Errc::invalid_argument if a field is out of its range
// (month 1..12, day within the month, hour 0..23, minute and second 0..59, microsecond below
// one million) or the year is outside -100000..100000.
[[nodiscard]] DEGITX_API Result<UtcTime> make_utc_time(std::int32_t year, unsigned month,
                                                       unsigned day, unsigned hour = 0,
                                                       unsigned minute = 0, unsigned second = 0,
                                                       std::uint32_t microsecond = 0) noexcept;

// "YYYY-MM-DDTHH:MM:SS[.ffffff]Z". The fraction is omitted for whole seconds and otherwise has
// 3 or 6 digits, whichever is exact. Years outside 0000..9999 are written in the ISO 8601
// expanded form (a sign and at least four digits), which RFC 3339 and parse_rfc3339 reject.
[[nodiscard]] DEGITX_API std::string format_rfc3339(UtcTime time);
DEGITX_API void append_rfc3339(std::string& out, UtcTime time);

// "YYYY-MM-DD(T|t| )HH:MM:SS[.fraction](Z|z|+HH:MM|-HH:MM)". Fraction digits beyond
// microseconds are truncated. "-00:00" (unknown local offset) is accepted as UTC.
[[nodiscard]] DEGITX_API Result<UtcTime> parse_rfc3339(std::string_view text) noexcept;

// IMF-fixdate, "Sun, 06 Nov 1994 08:49:37 GMT" (the only form HTTP senders may generate).
// Sub-second parts are dropped. Years outside 0000..9999 as in format_rfc3339.
[[nodiscard]] DEGITX_API std::string format_http_date(UtcTime time);

// The three forms HTTP recipients must accept (RFC 9110 §5.6.7), case-sensitive as specified:
//   IMF-fixdate  "Sun, 06 Nov 1994 08:49:37 GMT"
//   rfc850-date  "Sunday, 06-Nov-94 08:49:37 GMT"   (two-digit years: 00..49 -> 20xx,
//                                                    50..99 -> 19xx, as RFC 5322 §4.3)
//   asctime      "Sun Nov  6 08:49:37 1994"
// The day name must be valid but is not checked against the date.
[[nodiscard]] DEGITX_API Result<UtcTime> parse_http_date(std::string_view text) noexcept;

// Tolerant parsing for feeds and mail headers, where dates are often sloppy:
//   RFC 822 / 2822 style  "[Day[,]] D Mon YYYY H:MM[:SS] [zone] [(comment)]"
//     names in any case, full or abbreviated; extra whitespace; two-digit years as RFC 5322
//     (00..49 -> 20xx, 50..99 -> 19xx); a missing time is midnight; zones "+HHMM", "+HH:MM",
//     "+HH", UT / UTC / GMT / Z, the US zones EST..PDT; other letters (military zones,
//     unknown abbreviations) and a missing zone mean UTC, as RFC 5322 §4.3 recommends.
//   ISO 8601 style  "YYYY-MM-DD[(T| )HH:MM[:SS[.fraction]]][zone]"
//     any parse_rfc3339 text, plus a missing time or seconds, "+HHMM" offsets, no zone (UTC).
// Leading and trailing whitespace is ignored.
[[nodiscard]] DEGITX_API Result<UtcTime> parse_rss_date(std::string_view text) noexcept;

} // namespace degitx
