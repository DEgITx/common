#include <degitx/core/utf16.hpp>
#include <degitx/core/utf8.hpp>

#include <cstddef>
#include <format>
#include <string>
#include <string_view>

namespace degitx {
namespace {

constexpr bool is_high_surrogate(char16_t unit) noexcept {
    return unit >= 0xD800 && unit <= 0xDBFF;
}
constexpr bool is_low_surrogate(char16_t unit) noexcept {
    return unit >= 0xDC00 && unit <= 0xDFFF;
}

// Converts UTF-16 to UTF-8; an unpaired surrogate becomes U+FFFD when lossy, otherwise the
// conversion stops and returns its offset.
std::size_t convert_utf16(std::u16string_view text, std::string& out, bool lossy) {
    out.reserve(out.size() + text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char16_t unit = text[i];
        if (unit < 0x80) {
            out.push_back(static_cast<char>(unit));
            continue;
        }
        char32_t code_point = unit;
        if (is_high_surrogate(unit) && i + 1 < text.size() && is_low_surrogate(text[i + 1])) {
            code_point = 0x10000 + ((static_cast<char32_t>(unit) - 0xD800) << 10U) +
                         (static_cast<char32_t>(text[i + 1]) - 0xDC00);
            ++i;
        } else if (is_high_surrogate(unit) || is_low_surrogate(unit)) {
            if (!lossy) {
                return i;
            }
            code_point = kReplacementCharacter;
        }
        utf8_append(out, code_point);
    }
    return text.size();
}

} // namespace

Result<std::u16string> utf8_to_utf16(std::string_view text) {
    std::u16string out;
    out.reserve(text.size());
    std::size_t offset = 0;
    while (offset < text.size()) {
        const auto byte = static_cast<unsigned char>(text[offset]);
        if (byte < 0x80) {
            out.push_back(static_cast<char16_t>(byte));
            ++offset;
            continue;
        }
        const Utf8Decoded decoded = utf8_decode(text.substr(offset));
        if (!decoded.valid) {
            return Error{Errc::invalid_argument, std::format("invalid UTF-8 at byte {}", offset)};
        }
        if (decoded.code_point < 0x10000) {
            out.push_back(static_cast<char16_t>(decoded.code_point));
        } else {
            const char32_t value = decoded.code_point - 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (value >> 10U)));
            out.push_back(static_cast<char16_t>(0xDC00 + (value & 0x3FFU)));
        }
        offset += decoded.size;
    }
    return out;
}

Result<std::string> utf16_to_utf8(std::u16string_view text) {
    std::string out;
    const std::size_t stop = convert_utf16(text, out, false);
    if (stop != text.size()) {
        return Error{Errc::invalid_argument,
                     std::format("unpaired UTF-16 surrogate at unit {}", stop)};
    }
    return out;
}

std::string utf16_to_utf8_lossy(std::u16string_view text) {
    std::string out;
    static_cast<void>(convert_utf16(text, out, true));
    return out;
}

} // namespace degitx
