#include <degitx/core/endian.hpp>
#include <degitx/core/parse.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/json/reader.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>

namespace degitx::json::detail {
namespace {

constexpr std::uint64_t kOnes = 0x0101010101010101ULL;
constexpr std::uint64_t kHighBits = 0x8080808080808080ULL;

// SWAR: whether any byte of `word` is zero / below `limit` (limit <= 128). Exact as a yes/no
// answer; which byte is unknown, so callers rescan bytewise.
constexpr bool has_zero_byte(std::uint64_t word) noexcept {
    return ((word - kOnes) & ~word & kHighBits) != 0;
}
constexpr bool has_byte_below(std::uint64_t word, std::uint64_t limit) noexcept {
    return ((word - kOnes * limit) & ~word & kHighBits) != 0;
}

constexpr bool is_digit(char c) noexcept {
    return c >= '0' && c <= '9';
}

constexpr int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// True if [first, last) is valid UTF-8; otherwise `bad` points at the first invalid byte.
bool valid_utf8(const char* first, const char* last, const char*& bad) noexcept {
    const auto size = static_cast<std::size_t>(last - first);
    const std::size_t valid = utf8_valid_prefix(std::string_view(first, size));
    bad = first + valid;
    return valid == size;
}

} // namespace

Scanner::Scanner(std::string_view text, const ParseOptions& options) noexcept
    : begin_(text.data()),
      p_(text.data()),
      end_(text.data() + text.size()),
      token_(text.data()),
      allow_comments_(options.allow_comments) {}

bool Scanner::skip_comment() noexcept {
    // p_ at '/'.
    if (end_ - p_ < 2) {
        return fail("expected a comment after '/'");
    }
    if (p_[1] == '/') {
        const char* newline = std::find(p_ + 2, end_, '\n');
        p_ = newline == end_ ? end_ : newline + 1;
        return true;
    }
    if (p_[1] == '*') {
        for (const char* s = p_ + 2; end_ - s >= 2; ++s) {
            if (s[0] == '*' && s[1] == '/') {
                p_ = s + 2;
                return true;
            }
        }
        return fail("unterminated comment");
    }
    return fail("expected a comment after '/'");
}

bool Scanner::read_string() {
    // p_ at the opening quote.
    const char* const start = p_ + 1;
    const char* s = start;
    bool non_ascii = false;
    for (;;) {
        // Eight bytes at a time while none is '"', '\\' or a control character.
        while (end_ - s >= 8) {
            const auto word = load_le<std::uint64_t>(s);
            if (has_zero_byte(word ^ (kOnes * '"')) || has_zero_byte(word ^ (kOnes * '\\')) ||
                has_byte_below(word, 0x20)) {
                break;
            }
            non_ascii = non_ascii || (word & kHighBits) != 0;
            s += 8;
        }
        if (s == end_) {
            return fail_at(p_, "unterminated string");
        }
        const auto c = static_cast<unsigned char>(*s);
        if (c == '"') {
            break;
        }
        if (c == '\\') {
            return decode_escapes(start);
        }
        if (c < 0x20) {
            return fail_at(s, "control character in a string (must be escaped)");
        }
        non_ascii = non_ascii || c >= 0x80;
        ++s;
    }
    const char* bad = nullptr;
    if (non_ascii && !valid_utf8(start, s, bad)) {
        return fail_at(bad, "invalid UTF-8 in a string");
    }
    string_data_ = start;
    string_size_ = static_cast<std::size_t>(s - start);
    p_ = s + 1;
    return true;
}

bool Scanner::decode_escapes(const char* start) {
    // A decoded string is never longer than its source (an escape of 2..12 bytes decodes to 1..4),
    // so output room for the source read so far is enough; scratch_ only grows, and is reused.
    std::size_t used = 0;
    const auto reserve = [&](std::size_t source_bytes) {
        if (source_bytes > scratch_.size()) {
            scratch_.resize((std::max)(source_bytes, scratch_.size() * 2));
        }
    };
    const char* run = start; // start of the escape-free run not yet copied
    bool run_non_ascii = false;
    const auto flush = [&](const char* run_end) {
        const char* bad = nullptr;
        if (run_non_ascii && !valid_utf8(run, run_end, bad)) {
            return fail_at(bad, "invalid UTF-8 in a string");
        }
        const auto size = static_cast<std::size_t>(run_end - run);
        if (size != 0) {
            reserve(static_cast<std::size_t>(run_end - start));
            std::memcpy(scratch_.data() + used, run, size);
            used += size;
        }
        run_non_ascii = false;
        return true;
    };
    const auto put = [&](char c) {
        scratch_[used++] = c;
    };
    const auto read_hex4 = [&](const char* at, std::uint32_t& value) {
        if (end_ - at < 4) {
            return false;
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const int digit = hex_value(at[i]);
            if (digit < 0) {
                return false;
            }
            value = (value << 4U) | static_cast<std::uint32_t>(digit);
        }
        return true;
    };

    const char* s = start;
    for (;;) {
        // Eight bytes at a time while none is '"', '\\' or a control character.
        while (end_ - s >= 8) {
            const auto word = load_le<std::uint64_t>(s);
            if (has_zero_byte(word ^ (kOnes * '"')) || has_zero_byte(word ^ (kOnes * '\\')) ||
                has_byte_below(word, 0x20)) {
                break;
            }
            run_non_ascii = run_non_ascii || (word & kHighBits) != 0;
            s += 8;
        }
        if (s == end_) {
            return fail_at(p_, "unterminated string");
        }
        const auto c = static_cast<unsigned char>(*s);
        if (c == '"') {
            break;
        }
        if (c < 0x20) {
            return fail_at(s, "control character in a string (must be escaped)");
        }
        if (c != '\\') {
            run_non_ascii = run_non_ascii || c >= 0x80;
            ++s;
            continue;
        }
        if (!flush(s)) {
            return false;
        }
        const char* const escape = s;
        if (end_ - s < 2) {
            return fail_at(p_, "unterminated string");
        }
        // Room for this escape's output: at most as long as the escape itself.
        reserve(static_cast<std::size_t>(s - start) + 12);
        switch (s[1]) {
        case '"':
            put('"');
            break;
        case '\\':
            put('\\');
            break;
        case '/':
            put('/');
            break;
        case 'b':
            put('\b');
            break;
        case 'f':
            put('\f');
            break;
        case 'n':
            put('\n');
            break;
        case 'r':
            put('\r');
            break;
        case 't':
            put('\t');
            break;
        case 'u': {
            std::uint32_t unit = 0;
            if (!read_hex4(s + 2, unit)) {
                return fail_at(escape, "invalid \\u escape (expected 4 hex digits)");
            }
            s += 6;
            char32_t code_point = unit;
            if (unit >= 0xDC00 && unit <= 0xDFFF) {
                return fail_at(escape, "unpaired low surrogate in a \\u escape");
            }
            if (unit >= 0xD800 && unit <= 0xDBFF) {
                std::uint32_t low = 0;
                if (end_ - s < 2 || s[0] != '\\' || s[1] != 'u' || !read_hex4(s + 2, low) ||
                    low < 0xDC00 || low > 0xDFFF) {
                    return fail_at(escape, "unpaired high surrogate in a \\u escape");
                }
                s += 6;
                code_point = 0x10000 + ((unit - 0xD800) << 10U) + (low - 0xDC00);
            }
            std::array<char, kUtf8MaxSequenceSize> encoded{};
            const std::size_t size = utf8_encode(code_point, encoded);
            std::memcpy(scratch_.data() + used, encoded.data(), size);
            used += size;
            run = s;
            continue;
        }
        default:
            return fail_at(escape, "invalid escape sequence");
        }
        s += 2;
        run = s;
    }
    if (!flush(s)) {
        return false;
    }
    string_data_ = scratch_.data();
    string_size_ = used;
    p_ = s + 1;
    return true;
}

bool Scanner::read_number(Number& out) noexcept {
    const char* const start = p_;
    const char* s = p_;
    const bool negative = *s == '-';
    if (negative) {
        ++s;
    }
    if (s == end_ || !is_digit(*s)) {
        return fail_at(s, "expected a digit");
    }
    std::uint64_t magnitude = 0;
    bool overflow = false;
    int digits = 0; // digits accumulated into magnitude (integer and fraction part)
    if (*s == '0') {
        ++s;
        digits = 1;
        if (s != end_ && is_digit(*s)) {
            return fail_at(s, "leading zeros are not allowed");
        }
    } else {
        // Nineteen digits always fit in uint64_t: no overflow check until then.
        for (; s != end_ && is_digit(*s) && digits < 19; ++s) {
            magnitude = magnitude * 10 + static_cast<std::uint64_t>(*s - '0');
            ++digits;
        }
        constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
        for (; s != end_ && is_digit(*s); ++s) {
            const auto digit = static_cast<std::uint64_t>(*s - '0');
            if (overflow || magnitude > (kMax - digit) / 10) {
                overflow = true;
            } else {
                magnitude = magnitude * 10 + digit;
                ++digits;
            }
        }
    }
    // Decimal digits beyond the 19 that always fit make the fast path below inexact.
    bool truncated = overflow;
    int fraction_digits = 0;
    bool fractional = false;
    if (s != end_ && *s == '.') {
        ++s;
        if (s == end_ || !is_digit(*s)) {
            return fail_at(s, "expected a digit after the decimal point");
        }
        for (; s != end_ && is_digit(*s); ++s) {
            if (digits < 19) {
                magnitude = magnitude * 10 + static_cast<std::uint64_t>(*s - '0');
                ++digits;
                ++fraction_digits;
            } else {
                truncated = true;
            }
        }
        fractional = true;
    }
    int exponent = 0;
    if (s != end_ && (*s == 'e' || *s == 'E')) {
        ++s;
        bool negative_exponent = false;
        if (s != end_ && (*s == '+' || *s == '-')) {
            negative_exponent = *s == '-';
            ++s;
        }
        if (s == end_ || !is_digit(*s)) {
            return fail_at(s, "expected a digit in the exponent");
        }
        for (; s != end_ && is_digit(*s); ++s) {
            if (exponent < 100000) { // far beyond any double; keeps the int from overflowing
                exponent = exponent * 10 + (*s - '0');
            }
        }
        if (negative_exponent) {
            exponent = -exponent;
        }
        fractional = true;
    }

    constexpr auto kInt64Max = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (!fractional && !overflow) {
        if (!negative && magnitude <= kInt64Max) {
            out.kind = NumberKind::int64;
            out.i = static_cast<std::int64_t>(magnitude);
            p_ = s;
            return true;
        }
        if (!negative) {
            out.kind = NumberKind::uint64;
            out.u = magnitude;
            p_ = s;
            return true;
        }
        if (magnitude != 0 && magnitude <= kInt64Max + 1) {
            out.kind = NumberKind::int64;
            // -(magnitude) without overflow at INT64_MIN.
            out.i = static_cast<std::int64_t>(0 - magnitude);
            p_ = s;
            return true;
        }
        // -0 keeps its sign as a double; larger negatives do not fit int64_t.
    }

    // Clinger's fast path: a mantissa below 2^53 and a power of ten up to 10^22 are both exact
    // doubles, so one IEEE multiplication or division gives the correctly rounded result.
    // Covers typical data (prices, coordinates with a few decimals); the rest takes the full
    // conversion.
    const int decimal_exponent = exponent - fraction_digits;
    if (!truncated && magnitude <= (std::uint64_t{1} << 53U) && decimal_exponent >= -22 &&
        decimal_exponent <= 22) {
        static constexpr std::array<double, 23> kPowers = {
            1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,  1e8,  1e9,  1e10, 1e11,
            1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
        auto value = static_cast<double>(magnitude);
        if (decimal_exponent < 0) {
            value /= kPowers[static_cast<std::size_t>(-decimal_exponent)];
        } else {
            value *= kPowers[static_cast<std::size_t>(decimal_exponent)];
        }
        out.kind = NumberKind::float64;
        out.d = negative ? -value : value;
        p_ = s;
        return true;
    }
    const Result<double> value =
        parse_double(std::string_view(start, static_cast<std::size_t>(s - start)));
    if (!value) {
        return fail_at(start, "number out of range");
    }
    out.kind = NumberKind::float64;
    out.d = *value;
    p_ = s;
    return true;
}

bool Scanner::read_literal(std::string_view literal) noexcept {
    if (static_cast<std::size_t>(end_ - p_) < literal.size() ||
        std::memcmp(p_, literal.data(), literal.size()) != 0) {
        return fail("invalid literal (expected true, false or null)");
    }
    p_ += literal.size();
    return true;
}

bool Scanner::fail(const char* what) noexcept {
    return fail_at(p_, what);
}

bool Scanner::fail_at(const char* position, const char* what) noexcept {
    if (error_what_ == nullptr) {
        error_what_ = what;
        error_at_ = position;
    }
    return false;
}

bool Scanner::fail_limit(const char* what) noexcept {
    if (error_what_ == nullptr) {
        error_code_ = Errc::limit_exceeded;
    }
    return fail(what);
}

std::string Scanner::position_text(const char* position) const {
    std::size_t line = 1;
    const char* line_start = begin_;
    for (const char* s = begin_; s != position; ++s) {
        if (*s == '\n') {
            ++line;
            line_start = s + 1;
        }
    }
    return std::format("line {}, column {}", line, position - line_start + 1);
}

Error Scanner::error() const {
    DEGITX_ASSERT(error_what_ != nullptr);
    return Error{error_code_,
                 std::format("invalid JSON at {}: {}", position_text(error_at_), error_what_)};
}

Error Scanner::handler_error(std::string_view reason) const {
    return Error{Errc::parse_error,
                 std::format("invalid JSON at {}: {}", position_text(token_), reason)};
}

Error Scanner::cancelled() const {
    return Error{Errc::cancelled,
                 std::format("JSON parsing stopped by the handler at {}", position_text(token_))};
}

Error Scanner::size_error(std::size_t size, std::size_t limit) {
    return Error{
        Errc::limit_exceeded,
        std::format("JSON document of {} bytes exceeds the limit of {} bytes", size, limit)};
}

} // namespace degitx::json::detail
