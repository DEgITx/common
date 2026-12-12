#include <degitx/core/ascii.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/strings.hpp>
#include <degitx/core/time.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx {
namespace {

constexpr std::array<std::string_view, 7> kDayNames = {"Sun", "Mon", "Tue", "Wed",
                                                       "Thu", "Fri", "Sat"};
constexpr std::array<std::string_view, 7> kLongDayNames = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
constexpr std::array<std::string_view, 12> kMonthNames = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr std::array<std::string_view, 12> kLongMonthNames = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December"};

// --- formatting ------------------------------------------------------------------------------

// The longest output (an expanded year of a far-off UtcTime plus a fraction) fits easily; text is
// built on the stack and appended to the string at once.
class TextBuffer {
public:
    void push_back(char c) noexcept {
        DEGITX_ASSERT(size_ < data_.size());
        data_[size_++] = c;
    }

    void append(std::string_view text) noexcept {
        for (const char c : text) {
            push_back(c);
        }
    }

    // `value` in decimal, zero-padded to at least `width` digits.
    void append_digits(std::uint64_t value, std::size_t width) noexcept {
        std::array<char, 20> digits{};
        std::size_t count = 0;
        do {
            digits[count++] = static_cast<char>('0' + (value % 10));
            value /= 10;
        } while (value != 0);
        for (; count < width; ++count) {
            digits[count] = '0';
        }
        while (count != 0) {
            push_back(digits[--count]);
        }
    }

    // Four digits for 0000..9999, otherwise the ISO 8601 expanded form.
    void append_year(std::int32_t year) noexcept {
        if (year < 0) {
            push_back('-');
        } else if (year > 9999) {
            push_back('+');
        }
        const std::int64_t wide = year;
        append_digits(static_cast<std::uint64_t>(wide < 0 ? -wide : wide), 4);
    }

    [[nodiscard]] std::string_view view() const noexcept { return {data_.data(), size_}; }

private:
    std::array<char, 64> data_{};
    std::size_t size_ = 0;
};

// --- parsing ---------------------------------------------------------------------------------

class Cursor {
public:
    explicit Cursor(std::string_view text) noexcept : text_(text) {}

    [[nodiscard]] bool done() const noexcept { return position_ == text_.size(); }

    [[nodiscard]] bool at(char c) const noexcept { return !done() && text_[position_] == c; }

    bool consume(char c) noexcept {
        if (at(c)) {
            ++position_;
            return true;
        }
        return false;
    }

    bool literal(std::string_view expected) noexcept {
        if (text_.substr(position_).starts_with(expected)) {
            position_ += expected.size();
            return true;
        }
        return false;
    }

    // Exactly `count` digits.
    bool digits(std::size_t count, unsigned& value) noexcept {
        if (text_.size() - position_ < count) {
            return false;
        }
        unsigned result = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const char c = text_[position_ + i];
            if (!ascii_is_digit(c)) {
                return false;
            }
            result = (result * 10) + static_cast<unsigned>(c - '0');
        }
        position_ += count;
        value = result;
        return true;
    }

    // `min`..`max` digits; returns how many were read (0 on failure).
    std::size_t digits_between(std::size_t min, std::size_t max, unsigned& value) noexcept {
        std::size_t count = 0;
        unsigned result = 0;
        while (count < max && position_ + count < text_.size() &&
               ascii_is_digit(text_[position_ + count])) {
            result = (result * 10) + static_cast<unsigned>(text_[position_ + count] - '0');
            ++count;
        }
        if (count < min) {
            return 0;
        }
        position_ += count;
        value = result;
        return count;
    }

    // A fraction of a second after the '.', truncated to microseconds; at least one digit.
    bool fraction(std::uint32_t& microsecond) noexcept {
        std::size_t count = 0;
        std::uint32_t result = 0;
        while (!done() && ascii_is_digit(text_[position_])) {
            if (count < 6) {
                result = (result * 10) + static_cast<std::uint32_t>(text_[position_] - '0');
            }
            ++count;
            ++position_;
        }
        for (std::size_t i = count; i < 6; ++i) {
            result *= 10;
        }
        microsecond = result;
        return count != 0;
    }

    std::string_view letters() noexcept {
        const std::size_t begin = position_;
        while (!done() && ascii_is_alpha(text_[position_])) {
            ++position_;
        }
        return text_.substr(begin, position_ - begin);
    }

    // Exactly one of `names` (case-sensitive), as its index.
    template <std::size_t N>
    bool name(const std::array<std::string_view, N>& names, unsigned& index) noexcept {
        for (std::size_t i = 0; i < N; ++i) {
            if (text_.substr(position_).starts_with(names[i])) {
                position_ += names[i].size();
                index = static_cast<unsigned>(i);
                return true;
            }
        }
        return false;
    }

    // "(...)" without nesting, as RFC 5322 comments appear after zones: "+0000 (UTC)".
    bool skip_comment() noexcept {
        if (!consume('(')) {
            return false;
        }
        const std::size_t close = text_.find(')', position_);
        if (close == std::string_view::npos) {
            return false;
        }
        position_ = close + 1;
        return true;
    }

    std::size_t skip_spaces() noexcept {
        const std::size_t begin = position_;
        while (!done() && ascii_is_space(text_[position_])) {
            ++position_;
        }
        return position_ - begin;
    }

private:
    std::string_view text_;
    std::size_t position_ = 0;
};

struct Fields {
    unsigned year = 0;
    unsigned month = 1;
    unsigned day = 1;
    unsigned hour = 0;
    unsigned minute = 0;
    unsigned second = 0; // 0..60
    std::uint32_t microsecond = 0;
    int offset_minutes = 0; // local time = UTC + offset
};

Result<UtcTime> to_time(const Fields& f) noexcept {
    if (f.year > 9999 || f.month < 1 || f.month > 12 || f.day < 1 ||
        f.day > detail::days_in_month(f.year, f.month) || f.hour > 23 || f.minute > 59 ||
        f.second > 60) {
        return Errc::parse_error;
    }
    const std::int64_t seconds = (detail::days_from_civil(f.year, f.month, f.day) * 86400) +
                                 (std::int64_t{f.hour} * 3600) + (std::int64_t{f.minute} * 60) +
                                 f.second - (static_cast<std::int64_t>(f.offset_minutes) * 60);
    return UtcTime{std::chrono::microseconds{(seconds * 1'000'000) + f.microsecond}};
}

// "+HH:MM" / "-HH:MM" after the sign; with `lenient` also "+HHMM" and "+HH".
bool parse_offset(Cursor& c, bool lenient, int& offset_minutes) noexcept {
    const bool negative = c.consume('-');
    if (!negative && !c.consume('+')) {
        return false;
    }
    unsigned hours = 0;
    unsigned minutes = 0;
    if (!c.digits(2, hours)) {
        return false;
    }
    if (c.consume(':')) {
        if (!c.digits(2, minutes)) {
            return false;
        }
    } else if (!lenient) {
        return false;
    } else {
        static_cast<void>(c.digits(2, minutes)); // "+HHMM" or "+HH"
    }
    if (hours > 23 || minutes > 59) {
        return false;
    }
    const int total = static_cast<int>((hours * 60) + minutes);
    offset_minutes = negative ? -total : total;
    return true;
}

// Two-digit years: RFC 5322 §4.3 (and three-digit years count from 1900).
unsigned expand_year(unsigned year, std::size_t digits) noexcept {
    if (digits == 2) {
        return year < 50 ? year + 2000 : year + 1900;
    }
    return digits == 3 ? year + 1900 : year;
}

bool parse_hms(Cursor& c, Fields& f) noexcept {
    return c.digits(2, f.hour) && c.consume(':') && c.digits(2, f.minute) && c.consume(':') &&
           c.digits(2, f.second);
}

// --- HTTP ------------------------------------------------------------------------------------

// "Sun, 06 Nov 1994 08:49:37 GMT"
bool parse_imf_fixdate(Cursor& c, Fields& f) noexcept {
    unsigned index = 0;
    if (!c.name(kDayNames, index) || !c.literal(", ") || !c.digits(2, f.day) || !c.consume(' ') ||
        !c.name(kMonthNames, f.month) || !c.consume(' ') || !c.digits(4, f.year) ||
        !c.consume(' ') || !parse_hms(c, f)) {
        return false;
    }
    ++f.month;
    return c.literal(" GMT");
}

// "Sunday, 06-Nov-94 08:49:37 GMT"
bool parse_rfc850_date(Cursor& c, Fields& f) noexcept {
    unsigned index = 0;
    if (!c.name(kLongDayNames, index) || !c.literal(", ") || !c.digits(2, f.day) ||
        !c.consume('-') || !c.name(kMonthNames, f.month) || !c.consume('-') ||
        !c.digits(2, f.year) || !c.consume(' ') || !parse_hms(c, f)) {
        return false;
    }
    ++f.month;
    f.year = expand_year(f.year, 2);
    return c.literal(" GMT");
}

// "Sun Nov  6 08:49:37 1994"
bool parse_asctime_date(Cursor& c, Fields& f) noexcept {
    unsigned index = 0;
    if (!c.name(kDayNames, index) || !c.consume(' ') || !c.name(kMonthNames, f.month) ||
        !c.consume(' ')) {
        return false;
    }
    ++f.month;
    if (c.consume(' ')) {
        if (!c.digits(1, f.day)) {
            return false;
        }
    } else if (!c.digits(2, f.day)) {
        return false;
    }
    return c.consume(' ') && parse_hms(c, f) && c.consume(' ') && c.digits(4, f.year);
}

// --- tolerant parsing ------------------------------------------------------------------------

// Index of the name of which `word` is the full form, the abbreviation or (for words of at
// least three letters) a prefix of the full form, ignoring case: "jan", "JANUARY", "Sept".
template <std::size_t N>
bool find_name(std::string_view word, const std::array<std::string_view, N>& long_names,
               unsigned& index) noexcept {
    if (word.size() < 3) {
        return false;
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (istarts_with(long_names[i], word)) {
            index = static_cast<unsigned>(i);
            return true;
        }
    }
    return false;
}

// Zone names of RFC 5322 §4.3 (obs-zone); any other letters count as UTC.
int zone_offset_minutes(std::string_view zone) noexcept {
    struct Zone {
        std::string_view name;
        int hours;
    };
    constexpr std::array<Zone, 8> kZones = {{{.name = "EST", .hours = -5},
                                             {.name = "EDT", .hours = -4},
                                             {.name = "CST", .hours = -6},
                                             {.name = "CDT", .hours = -5},
                                             {.name = "MST", .hours = -7},
                                             {.name = "MDT", .hours = -6},
                                             {.name = "PST", .hours = -8},
                                             {.name = "PDT", .hours = -7}}};
    for (const Zone& z : kZones) {
        if (iequals(zone, z.name)) {
            return z.hours * 60;
        }
    }
    return 0;
}

// An optional zone: numeric offset or letters. False only for a malformed numeric offset.
bool parse_lenient_zone(Cursor& c, Fields& f) noexcept {
    if (c.at('+') || c.at('-')) {
        return parse_offset(c, true, f.offset_minutes);
    }
    const std::string_view zone = c.letters();
    if (!zone.empty()) {
        f.offset_minutes = zone_offset_minutes(zone);
    }
    return true;
}

// "H:MM[:SS[.fraction]]" with a one- or two-digit hour.
bool parse_lenient_time(Cursor& c, Fields& f) noexcept {
    if (c.digits_between(1, 2, f.hour) == 0 || !c.consume(':') || !c.digits(2, f.minute)) {
        return false;
    }
    if (c.consume(':')) {
        if (!c.digits(2, f.second)) {
            return false;
        }
        if (c.consume('.') && !c.fraction(f.microsecond)) {
            return false;
        }
    }
    return true;
}

// "[Day[,]] D Mon YYYY [H:MM[:SS]] [zone] [(comment)]"
bool parse_rfc822_lenient(Cursor& c, Fields& f) noexcept {
    unsigned index = 0;
    const std::string_view day_name = c.letters();
    if (!day_name.empty()) {
        if (!find_name(day_name, kLongDayNames, index)) {
            return false;
        }
        c.skip_spaces();
        c.consume(',');
        c.skip_spaces();
    }
    if (c.digits_between(1, 2, f.day) == 0) {
        return false;
    }
    const auto separator = [&c] {
        return c.skip_spaces() != 0 || c.consume('-');
    };
    if (!separator() || !find_name(c.letters(), kLongMonthNames, f.month) || !separator()) {
        return false;
    }
    ++f.month;
    const std::size_t year_digits = c.digits_between(2, 4, f.year);
    if (year_digits == 0) {
        return false;
    }
    f.year = expand_year(f.year, year_digits);
    if (c.skip_spaces() == 0 || c.done()) {
        return c.done();
    }
    if (!parse_lenient_time(c, f)) {
        return false;
    }
    c.skip_spaces();
    if (!parse_lenient_zone(c, f)) {
        return false;
    }
    c.skip_spaces();
    if (c.at('(')) {
        if (!c.skip_comment()) {
            return false;
        }
        c.skip_spaces();
    }
    return c.done();
}

// "YYYY-MM-DD[(T|t| )HH:MM[:SS[.fraction]]][zone]"
bool parse_iso_lenient(Cursor& c, Fields& f) noexcept {
    if (!c.digits(4, f.year) || !c.consume('-') || !c.digits(2, f.month) || !c.consume('-') ||
        !c.digits(2, f.day)) {
        return false;
    }
    if (c.done()) {
        return true;
    }
    if (!c.consume('T') && !c.consume('t') && c.skip_spaces() == 0) {
        return false;
    }
    if (!c.digits(2, f.hour) || !c.consume(':') || !c.digits(2, f.minute)) {
        return false;
    }
    if (c.consume(':')) {
        if (!c.digits(2, f.second)) {
            return false;
        }
        if (c.consume('.') && !c.fraction(f.microsecond)) {
            return false;
        }
    }
    c.skip_spaces();
    if (!c.consume('Z') && !c.consume('z') && !parse_lenient_zone(c, f)) {
        return false;
    }
    return c.done();
}

} // namespace

UtcTime utc_now() noexcept {
    return std::chrono::floor<std::chrono::microseconds>(std::chrono::system_clock::now());
}

Result<UtcTime> make_utc_time(std::int32_t year, unsigned month, unsigned day, unsigned hour,
                              unsigned minute, unsigned second,
                              std::uint32_t microsecond) noexcept {
    if (year < -100000 || year > 100000 || month < 1 || month > 12 || day < 1 ||
        day > detail::days_in_month(year, month) || hour > 23 || minute > 59 || second > 59 ||
        microsecond > 999'999) {
        return Errc::invalid_argument;
    }
    const std::int64_t seconds = (detail::days_from_civil(year, month, day) * 86400) +
                                 (std::int64_t{hour} * 3600) + (std::int64_t{minute} * 60) + second;
    return UtcTime{std::chrono::microseconds{(seconds * 1'000'000) + microsecond}};
}

void append_rfc3339(std::string& out, UtcTime time) {
    const UtcDateTime t = to_date_time(time);
    TextBuffer text;
    text.append_year(t.year);
    text.push_back('-');
    text.append_digits(t.month, 2);
    text.push_back('-');
    text.append_digits(t.day, 2);
    text.push_back('T');
    text.append_digits(t.hour, 2);
    text.push_back(':');
    text.append_digits(t.minute, 2);
    text.push_back(':');
    text.append_digits(t.second, 2);
    if (t.microsecond != 0) {
        text.push_back('.');
        if (t.microsecond % 1000 == 0) {
            text.append_digits(t.microsecond / 1000, 3);
        } else {
            text.append_digits(t.microsecond, 6);
        }
    }
    text.push_back('Z');
    out.append(text.view());
}

std::string format_rfc3339(UtcTime time) {
    std::string out;
    out.reserve(32);
    append_rfc3339(out, time);
    return out;
}

Result<UtcTime> parse_rfc3339(std::string_view text) noexcept {
    Cursor c(text);
    Fields f;
    if (!c.digits(4, f.year) || !c.consume('-') || !c.digits(2, f.month) || !c.consume('-') ||
        !c.digits(2, f.day)) {
        return Errc::parse_error;
    }
    if (!c.consume('T') && !c.consume('t') && !c.consume(' ')) {
        return Errc::parse_error;
    }
    if (!parse_hms(c, f)) {
        return Errc::parse_error;
    }
    if (c.consume('.') && !c.fraction(f.microsecond)) {
        return Errc::parse_error;
    }
    if (!c.consume('Z') && !c.consume('z') && !parse_offset(c, false, f.offset_minutes)) {
        return Errc::parse_error;
    }
    if (!c.done()) {
        return Errc::parse_error;
    }
    return to_time(f);
}

std::string format_http_date(UtcTime time) {
    const UtcDateTime t = to_date_time(time);
    TextBuffer text;
    text.append(kDayNames[t.weekday]);
    text.append(", ");
    text.append_digits(t.day, 2);
    text.push_back(' ');
    text.append(kMonthNames[t.month - 1U]);
    text.push_back(' ');
    text.append_year(t.year);
    text.push_back(' ');
    text.append_digits(t.hour, 2);
    text.push_back(':');
    text.append_digits(t.minute, 2);
    text.push_back(':');
    text.append_digits(t.second, 2);
    text.append(" GMT");
    return std::string(text.view());
}

Result<UtcTime> parse_http_date(std::string_view text) noexcept {
    Fields f;
    bool parsed = false;
    if (text.size() > 3 && text[3] == ',') {
        Cursor c(text);
        parsed = parse_imf_fixdate(c, f) && c.done();
    } else if (text.size() > 3 && text[3] == ' ') {
        Cursor c(text);
        parsed = parse_asctime_date(c, f) && c.done();
    } else {
        Cursor c(text);
        parsed = parse_rfc850_date(c, f) && c.done();
    }
    if (!parsed) {
        return Errc::parse_error;
    }
    return to_time(f);
}

Result<UtcTime> parse_rss_date(std::string_view text) noexcept {
    text = trim(text);
    Cursor c(text);
    Fields f;
    const bool iso = text.size() > 4 && ascii_is_digit(text[0]) && text[4] == '-';
    if (!(iso ? parse_iso_lenient(c, f) : parse_rfc822_lenient(c, f))) {
        return Errc::parse_error;
    }
    return to_time(f);
}

} // namespace degitx
