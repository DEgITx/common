#pragma once

// Locale-independent number parsing of a whole string.
//
//   parse_int<T>(text, base = 10)   integer of type T
//   parse_double(text)              double
//
// The whole text must be a number: no leading or trailing whitespace, no thousands separators,
// no "0x" prefix. One leading '+' is accepted (as in ii; std::from_chars rejects it). Results
// never depend on setlocale().
//
// Errors (bare, so failing is cheap and does not allocate; add context with with_context()):
//   Errc::parse_error    the text is not a number of the accepted form
//   Errc::out_of_range   the number is well-formed but does not fit into T / a finite double

#include <degitx/core/assert.hpp>
#include <degitx/core/error.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <charconv>
#include <concepts>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace degitx {

// Integer types other than bool and the character types (char, wchar_t, char8_t, char16_t,
// char32_t), which hold characters rather than numbers. signed char / unsigned char
// (std::int8_t / std::uint8_t) are integers here.
template <class T>
concept ParsableInteger =
    std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool> &&
    !std::same_as<std::remove_cv_t<T>, char> && !std::same_as<std::remove_cv_t<T>, wchar_t> &&
    !std::same_as<std::remove_cv_t<T>, char8_t> && !std::same_as<std::remove_cv_t<T>, char16_t> &&
    !std::same_as<std::remove_cv_t<T>, char32_t>;

// [+|-]digits in `base` (2..36; letters of either case for digits above 9). '-' only for
// signed T. Leading zeros are accepted. Examples: parse_int<int>("-42"), parse_int<std::uint32_t>
// ("ff", 16).
template <ParsableInteger T>
[[nodiscard]] Result<std::remove_cv_t<T>> parse_int(std::string_view text, int base = 10) noexcept {
    DEGITX_ASSERT(base >= 2 && base <= 36);
    if (!text.empty() && text.front() == '+') {
        text.remove_prefix(1);
        if (!text.empty() && text.front() == '-') {
            return Errc::parse_error;
        }
    }
    std::remove_cv_t<T> value{};
    const char* const last = text.data() + text.size();
    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): from_chars takes [first, last)
    const auto [end, error] = std::from_chars(text.data(), last, value, base);
    // Trailing garbage is a syntax error even when the digits before it overflow.
    if (end != last || error == std::errc::invalid_argument) {
        return Errc::parse_error;
    }
    if (error == std::errc::result_out_of_range) {
        return Errc::out_of_range;
    }
    return value;
}

// [+|-] followed by either
//   digits [. [digits]] | . digits, then optionally [e|E] [+|-] digits    (decimal)
//   inf | infinity | nan                                                   (any letter case)
// Decimal values are rounded correctly (round-to-nearest-even). Overflow beyond the largest
// finite double is Errc::out_of_range; underflow gives the nearest representable value
// (a subnormal or a signed zero), as JSON and most text formats expect. Hexadecimal floats and
// "nan(...)" payloads are not accepted.
[[nodiscard]] DEGITX_API Result<double> parse_double(std::string_view text) noexcept;

} // namespace degitx
