#include <degitx/core/assert.hpp>
#include <degitx/core/encoding.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace degitx {
namespace {

constexpr std::uint8_t kInvalid = 0xFF;
using DecodeTable = std::array<std::uint8_t, 256>;

constexpr std::string_view kHexLower = "0123456789abcdef";
constexpr std::string_view kHexUpper = "0123456789ABCDEF";
constexpr std::string_view kBase64 =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr std::string_view kBase64Url =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

consteval DecodeTable make_decode_table(std::string_view alphabet, bool ignore_case = false) {
    DecodeTable table{};
    table.fill(kInvalid);
    for (std::size_t i = 0; i < alphabet.size(); ++i) {
        table[static_cast<unsigned char>(alphabet[i])] = static_cast<std::uint8_t>(i);
        if (ignore_case && alphabet[i] >= 'a' && alphabet[i] <= 'z') {
            table[static_cast<unsigned char>(alphabet[i] - 'a' + 'A')] =
                static_cast<std::uint8_t>(i);
        }
    }
    return table;
}

constexpr DecodeTable kHexTable = make_decode_table(kHexLower, true);
constexpr DecodeTable kBase64Table = make_decode_table(kBase64);
constexpr DecodeTable kBase64UrlTable = make_decode_table(kBase64Url);

const unsigned char* as_uchars(std::string_view text) noexcept {
    return reinterpret_cast<const unsigned char*>(text.data());
}

// Offset of the first character at or after `from` that is not in the alphabet, or text.size().
std::size_t find_invalid(std::string_view text, const DecodeTable& table,
                         std::size_t from) noexcept {
    while (from < text.size() && table[static_cast<unsigned char>(text[from])] != kInvalid) {
        ++from;
    }
    return from;
}

Error invalid_character(std::string_view name, std::size_t offset) {
    return Error{Errc::parse_error, std::format("invalid {} character at offset {}", name, offset)};
}

// --- hex -------------------------------------------------------------------------------------

Status decode_hex(std::string_view text, unsigned char* out) {
    if (text.size() % 2 != 0) {
        return Error{Errc::parse_error, std::format("odd hex length {}", text.size())};
    }
    const unsigned char* in = as_uchars(text);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const std::uint8_t high = kHexTable[in[i]];
        const std::uint8_t low = kHexTable[in[i + 1]];
        if (((high | low) & 0xF0U) != 0) { // kInvalid has the high bits set, digits do not
            return invalid_character("hex", find_invalid(text, kHexTable, i));
        }
        out[i / 2] = static_cast<unsigned char>((high << 4U) | low);
    }
    return {};
}

// --- base64 ----------------------------------------------------------------------------------

std::string encode_base64(std::span<const std::byte> data, std::string_view alphabet, bool pad) {
    DEGITX_CHECK_MSG(data.size() <= std::numeric_limits<std::size_t>::max() / 4 * 3 - 3,
                     "base64_encode: input of {} bytes is too large", data.size());
    const std::size_t full = data.size() / 3;
    const std::size_t rest = data.size() % 3;
    std::size_t size = full * 4;
    if (rest != 0) {
        size += pad ? 4 : rest + 1;
    }
    std::string out(size, '\0');
    const auto* in = reinterpret_cast<const unsigned char*>(data.data());
    char* o = out.data();
    for (std::size_t i = 0; i < full; ++i, in += 3, o += 4) {
        const std::uint32_t v =
            (std::uint32_t{in[0]} << 16U) | (std::uint32_t{in[1]} << 8U) | in[2];
        o[0] = alphabet[v >> 18U];
        o[1] = alphabet[(v >> 12U) & 0x3FU];
        o[2] = alphabet[(v >> 6U) & 0x3FU];
        o[3] = alphabet[v & 0x3FU];
    }
    if (rest != 0) {
        const std::uint32_t v =
            (std::uint32_t{in[0]} << 16U) | (rest == 2 ? std::uint32_t{in[1]} << 8U : 0U);
        o[0] = alphabet[v >> 18U];
        o[1] = alphabet[(v >> 12U) & 0x3FU];
        if (rest == 2) {
            o[2] = alphabet[(v >> 6U) & 0x3FU];
        } else if (pad) {
            o[2] = '=';
        }
        if (pad) {
            o[3] = '=';
        }
    }
    return out;
}

Result<std::vector<std::byte>> decode_base64(std::string_view text, const DecodeTable& table,
                                             std::string_view name) {
    std::size_t padding = 0;
    if (!text.empty() && text.back() == '=') {
        padding = text.size() >= 2 && text[text.size() - 2] == '=' ? 2 : 1;
        if (text.size() % 4 != 0) {
            return Error{Errc::parse_error, std::format("incomplete {} padding", name)};
        }
    }
    const std::string_view body = text.substr(0, text.size() - padding);
    const std::size_t full = body.size() / 4;
    const std::size_t rest = body.size() % 4;
    if (rest == 1) {
        // A stray character (e.g. the first '=' of "QQ===") explains the length; report it.
        const std::size_t bad = find_invalid(body, table, 0);
        if (bad != body.size()) {
            return invalid_character(name, bad);
        }
        return Error{Errc::parse_error, std::format("invalid {} length {}", name, text.size())};
    }
    std::vector<std::byte> out((full * 3) + (rest == 0 ? 0 : rest - 1));
    const unsigned char* in = as_uchars(body);
    auto* o = reinterpret_cast<unsigned char*>(out.data());
    for (std::size_t i = 0; i < full; ++i, in += 4, o += 3) {
        const std::uint32_t a = table[in[0]];
        const std::uint32_t b = table[in[1]];
        const std::uint32_t c = table[in[2]];
        const std::uint32_t d = table[in[3]];
        if (((a | b | c | d) & 0x80U) != 0) {
            return invalid_character(name, find_invalid(body, table, i * 4));
        }
        const std::uint32_t v = (a << 18U) | (b << 12U) | (c << 6U) | d;
        o[0] = static_cast<unsigned char>(v >> 16U);
        o[1] = static_cast<unsigned char>(v >> 8U);
        o[2] = static_cast<unsigned char>(v);
    }
    if (rest != 0) {
        const std::uint32_t a = table[in[0]];
        const std::uint32_t b = table[in[1]];
        const std::uint32_t c = rest == 3 ? table[in[2]] : 0U;
        if (((a | b | c) & 0x80U) != 0) {
            return invalid_character(name, find_invalid(body, table, full * 4));
        }
        // The last character carries bits that do not form a whole byte; they must be zero.
        const std::uint32_t unused = rest == 2 ? (b & 0x0FU) : (c & 0x03U);
        if (unused != 0) {
            return Error{Errc::parse_error, std::format("non-zero trailing bits at offset {} in {}",
                                                        body.size() - 1, name)};
        }
        const std::uint32_t v = (a << 18U) | (b << 12U) | (c << 6U);
        o[0] = static_cast<unsigned char>(v >> 16U);
        if (rest == 3) {
            o[1] = static_cast<unsigned char>(v >> 8U);
        }
    }
    return out;
}

} // namespace

std::string hex_encode(std::span<const std::byte> data, HexCase letter_case) {
    DEGITX_CHECK_MSG(data.size() <= std::numeric_limits<std::size_t>::max() / 2,
                     "hex_encode: input of {} bytes is too large", data.size());
    const std::string_view digits = letter_case == HexCase::lower ? kHexLower : kHexUpper;
    std::string out(data.size() * 2, '\0');
    const auto* in = reinterpret_cast<const unsigned char*>(data.data());
    for (std::size_t i = 0; i < data.size(); ++i) {
        out[2 * i] = digits[in[i] >> 4U];
        out[(2 * i) + 1] = digits[in[i] & 0x0FU];
    }
    return out;
}

Result<std::vector<std::byte>> hex_decode(std::string_view text) {
    std::vector<std::byte> out(text.size() / 2);
    DEGITX_TRY(decode_hex(text, reinterpret_cast<unsigned char*>(out.data())));
    return out;
}

Status hex_decode_to(std::string_view text, std::span<std::byte> out) {
    if (text.size() != out.size() * 2) {
        return Error{Errc::invalid_argument,
                     std::format("{} hex digits do not encode {} bytes", text.size(), out.size())};
    }
    return decode_hex(text, reinterpret_cast<unsigned char*>(out.data()));
}

std::string base64_encode(std::span<const std::byte> data) {
    return encode_base64(data, kBase64, true);
}

std::string base64url_encode(std::span<const std::byte> data) {
    return encode_base64(data, kBase64Url, false);
}

Result<std::vector<std::byte>> base64_decode(std::string_view text) {
    return decode_base64(text, kBase64Table, "base64");
}

Result<std::vector<std::byte>> base64url_decode(std::string_view text) {
    return decode_base64(text, kBase64UrlTable, "base64url");
}

} // namespace degitx
