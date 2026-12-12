#include <degitx/core/ascii.hpp>
#include <degitx/core/parse.hpp>

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <system_error>
#include <version>

// std::from_chars for double: MSVC STL and libstdc++ (GCC 11+). libc++ implements it since
// version 20 but does not announce it yet, so libc++ (Apple, Android NDK) takes the strtod path.
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
#define DEGITX_PARSE_FROM_CHARS 1
#else
#define DEGITX_PARSE_FROM_CHARS 0
#include <degitx/core/platform/strtod.hpp>

#include <array>
#include <cerrno>
#include <cstring>
#include <string>
#endif

namespace degitx {
namespace {

struct DecimalScan {
    bool valid = false;
    bool zero = true; // every digit is 0
    // Decimal exponent of the first non-zero digit in scientific notation (1234.5 -> 3,
    // 0.0012 -> -3), saturated far beyond the double range. Meaningful when !zero.
    std::int64_t exponent = 0;
};

// Validates the decimal grammar of parse_double (without the sign) and estimates the magnitude,
// which tells overflow from underflow when the conversion reports a range error.
DecimalScan scan_decimal(std::string_view text) noexcept {
    constexpr std::int64_t kExponentLimit = 1'000'000;
    DecimalScan scan;
    std::size_t i = 0;
    std::size_t digits = 0;
    std::int64_t integer_digits_after_first = 0; // integer digits from the first non-zero one
    std::int64_t leading_fraction_zeros = 0;     // fraction zeros before the first non-zero digit
    for (; i < text.size() && ascii_is_digit(text[i]); ++i, ++digits) {
        if (text[i] != '0' || !scan.zero) {
            scan.zero = false;
            ++integer_digits_after_first;
        }
    }
    if (i < text.size() && text[i] == '.') {
        for (++i; i < text.size() && ascii_is_digit(text[i]); ++i, ++digits) {
            if (scan.zero) {
                if (text[i] == '0') {
                    ++leading_fraction_zeros;
                } else {
                    scan.zero = false;
                }
            }
        }
    }
    if (digits == 0) {
        return scan;
    }
    std::int64_t exponent = 0;
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        ++i;
        bool negative = false;
        if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
            negative = text[i] == '-';
            ++i;
        }
        if (i == text.size() || !ascii_is_digit(text[i])) {
            return scan;
        }
        for (; i < text.size() && ascii_is_digit(text[i]); ++i) {
            if (exponent < kExponentLimit) {
                exponent = exponent * 10 + (text[i] - '0');
            }
        }
        if (negative) {
            exponent = -exponent;
        }
    }
    if (i != text.size()) {
        return scan;
    }
    scan.valid = true;
    scan.exponent = (integer_digits_after_first > 0 ? integer_digits_after_first - 1
                                                    : -(leading_fraction_zeros + 1)) +
                    exponent;
    return scan;
}

double signed_zero(bool negative) noexcept {
    return negative ? -0.0 : 0.0;
}

// `number` is the validated text without a '+' sign (it may start with '-').
Result<double> convert(std::string_view number, bool negative, std::int64_t exponent) noexcept {
#if DEGITX_PARSE_FROM_CHARS
    double value = 0;
    const char* const first = number.data();
    const char* const last = first + number.size();
    const auto [end, error] = std::from_chars(first, last, value);
    if (error == std::errc{} && end == last) {
        return value;
    }
    if (error == std::errc::result_out_of_range) {
        // Standard libraries report underflow to zero as a range error too.
        if (exponent < 0) {
            return signed_zero(negative);
        }
        return Errc::out_of_range;
    }
    return Errc::internal; // the grammar was validated: from_chars must accept it
#else
    static_cast<void>(negative);
    static_cast<void>(exponent);
    // strtod needs a terminated string; numbers longer than the stack buffer are rare.
    std::array<char, 128> buffer{};
    std::string heap;
    const char* terminated = buffer.data();
    if (number.size() < buffer.size()) {
        std::memcpy(buffer.data(), number.data(), number.size());
    } else {
        heap.assign(number);
        terminated = heap.c_str();
    }
    errno = 0;
    char* end = nullptr;
    const double value = detail::strtod_c_locale(terminated, &end);
    if (end != terminated + number.size()) {
        return Errc::internal;
    }
    // ERANGE also flags underflow; then strtod already returns the nearest value.
    if (errno == ERANGE && std::isinf(value)) {
        return Errc::out_of_range;
    }
    return value;
#endif
}

} // namespace

Result<double> parse_double(std::string_view text) noexcept {
    std::string_view number = text;
    bool negative = false;
    if (!number.empty() && (number.front() == '+' || number.front() == '-')) {
        negative = number.front() == '-';
        if (!negative) {
            number.remove_prefix(1);
        }
    }
    const std::string_view body = negative ? number.substr(1) : number;
    if (iequals(body, "inf") || iequals(body, "infinity")) {
        return negative ? -std::numeric_limits<double>::infinity()
                        : std::numeric_limits<double>::infinity();
    }
    if (iequals(body, "nan")) {
        return std::copysign(std::numeric_limits<double>::quiet_NaN(), negative ? -1.0 : 1.0);
    }
    const DecimalScan scan = scan_decimal(body);
    if (!scan.valid) {
        return Errc::parse_error;
    }
    if (scan.zero) {
        return signed_zero(negative);
    }
    return convert(number, negative, scan.exponent);
}

} // namespace degitx
