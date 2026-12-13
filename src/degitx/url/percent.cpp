#include <degitx/core/ascii.hpp>
#include <degitx/url/detail/chars.hpp>
#include <degitx/url/percent.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::url {
namespace {

using detail::in_class;

[[nodiscard]] constexpr std::uint8_t mask_of(EncodeSet set) noexcept {
    switch (set) {
    case EncodeSet::unreserved:
        return detail::kUnreserved;
    case EncodeSet::path_segment:
        return detail::kPchar;
    case EncodeSet::path:
        return detail::kPath;
    case EncodeSet::query:
        return detail::kQuery;
    case EncodeSet::userinfo:
        return detail::kRegName;
    case EncodeSet::form:
        return detail::kFormSafe;
    }
    return detail::kUnreserved;
}

void append_escape(std::string& out, unsigned char byte) {
    out += '%';
    out += detail::kUpperHex[byte >> 4U];
    out += detail::kUpperHex[byte & 0xFU];
}

[[nodiscard]] bool is_escape_at(std::string_view text, std::size_t i) noexcept {
    return i + 2 < text.size() && ascii_is_hex_digit(text[i + 1]) &&
           ascii_is_hex_digit(text[i + 2]);
}

Status decode_to(std::string& out, std::string_view text, bool plus_is_space) {
    const std::size_t old_size = out.size();
    out.reserve(old_size + text.size());
    std::size_t run = 0; // start of the bytes not yet copied
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '%') {
            if (!is_escape_at(text, i)) {
                out.resize(old_size);
                return Error(Errc::parse_error, "percent-decoding: '%' without two hex digits");
            }
            out.append(text.substr(run, i - run));
            out += static_cast<char>((detail::hex_value(text[i + 1]) << 4U) |
                                     detail::hex_value(text[i + 2]));
            i += 2;
            run = i + 1;
        } else if (c == '+' && plus_is_space) {
            out.append(text.substr(run, i - run));
            out += ' ';
            run = i + 1;
        }
    }
    out.append(text.substr(run));
    return {};
}

// Bytes that no part of a URI may contain as they are.
[[nodiscard]] constexpr bool never_allowed(unsigned char byte) noexcept {
    if (byte <= 0x20 || byte >= 0x7F) {
        return true;
    }
    switch (byte) {
    case '"':
    case '<':
    case '>':
    case '\\':
    case '^':
    case '`':
    case '{':
    case '|':
    case '}':
        return true;
    default:
        return false;
    }
}

// [begin, end) of the authority in `text`, or an empty range at 0 when there is none.
struct Range {
    std::size_t begin = 0;
    std::size_t end = 0;
};

[[nodiscard]] Range find_authority(std::string_view text) noexcept {
    std::size_t start = 0;
    if (!text.empty() && ascii_is_alpha(text[0])) {
        std::size_t i = 1;
        while (i < text.size() &&
               (ascii_is_alnum(text[i]) || text[i] == '+' || text[i] == '-' || text[i] == '.')) {
            ++i;
        }
        if (i < text.size() && text[i] == ':') {
            start = i + 1;
        }
    }
    if (text.substr(start, 2) != "//") {
        return {};
    }
    const std::size_t begin = start + 2;
    const std::size_t end = text.find_first_of("/?#", begin);
    return {.begin = begin, .end = end == std::string_view::npos ? text.size() : end};
}

} // namespace

void percent_encode_to(std::string& out, std::string_view text, EncodeSet set) {
    const std::uint8_t mask = mask_of(set);
    out.reserve(out.size() + text.size());
    std::size_t run = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_class(c, mask)) {
            continue;
        }
        out.append(text.substr(run, i - run));
        if (c == ' ' && set == EncodeSet::form) {
            out += '+';
        } else {
            append_escape(out, static_cast<unsigned char>(c));
        }
        run = i + 1;
    }
    out.append(text.substr(run));
}

std::string percent_encode(std::string_view text, EncodeSet set) {
    std::string out;
    percent_encode_to(out, text, set);
    return out;
}

Status percent_decode_to(std::string& out, std::string_view text) {
    return decode_to(out, text, false);
}

Result<std::string> percent_decode(std::string_view text) {
    std::string out;
    DEGITX_TRY(decode_to(out, text, false));
    return out;
}

Status form_decode_to(std::string& out, std::string_view text) {
    return decode_to(out, text, true);
}

Result<std::string> form_decode(std::string_view text) {
    std::string out;
    DEGITX_TRY(decode_to(out, text, true));
    return out;
}

std::string sanitize(std::string_view text) {
    // WHATWG URL: C0 controls and spaces around the URL go, and so do tabs and newlines inside.
    while (!text.empty() && static_cast<unsigned char>(text.front()) <= 0x20) {
        text.remove_prefix(1);
    }
    while (!text.empty() && static_cast<unsigned char>(text.back()) <= 0x20) {
        text.remove_suffix(1);
    }
    std::string cleaned;
    if (text.find_first_of("\t\n\r") != std::string_view::npos) {
        cleaned.reserve(text.size());
        for (const char c : text) {
            if (c != '\t' && c != '\n' && c != '\r') {
                cleaned += c;
            }
        }
        text = cleaned;
    }

    const Range authority = find_authority(text);
    std::string out;
    out.reserve(text.size());
    bool fragment = false;
    std::size_t run = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const auto byte = static_cast<unsigned char>(c);
        bool escape = never_allowed(byte);
        if (c == '#') {
            escape = fragment;
            fragment = true;
        } else if (c == '%') {
            if (!is_escape_at(text, i)) {
                escape = true;
            }
        } else if (c == '[' || c == ']') {
            escape = i < authority.begin || i >= authority.end;
        }
        if (escape) {
            out.append(text.substr(run, i - run));
            append_escape(out, byte);
            run = i + 1;
        }
    }
    out.append(text.substr(run));
    return out;
}

} // namespace degitx::url
