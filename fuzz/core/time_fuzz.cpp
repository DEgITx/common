// Date parsers: no crash on any input; results stay in range; strict forms round-trip.

#include <degitx/core/assert.hpp>
#include <degitx/core/time.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

bool in_four_digit_years(degitx::UtcTime time) {
    const std::int32_t year = degitx::to_date_time(time).year;
    return year >= 0 && year <= 9999;
}

// Parsed years are 0000..9999; an offset or a leap second moves the instant by at most a day.
bool near_four_digit_years(degitx::UtcTime time) {
    const std::int32_t year = degitx::to_date_time(time).year;
    return year >= -1 && year <= 10000;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);

    if (const auto time = degitx::parse_rfc3339(text)) {
        DEGITX_CHECK(near_four_digit_years(*time));
        if (in_four_digit_years(*time)) {
            const auto again = degitx::parse_rfc3339(degitx::format_rfc3339(*time));
            DEGITX_CHECK(again.has_value() && *again == *time);
        }
    }
    if (const auto time = degitx::parse_http_date(text)) {
        DEGITX_CHECK(near_four_digit_years(*time));
        if (in_four_digit_years(*time)) {
            const auto again = degitx::parse_http_date(degitx::format_http_date(*time));
            DEGITX_CHECK(again.has_value() && *again == *time);
        }
    }
    if (const auto time = degitx::parse_rss_date(text)) {
        DEGITX_CHECK(near_four_digit_years(*time));
    }
    return 0;
}
