#include <degitx/core/utf8.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace degitx {
namespace {

constexpr std::uint64_t kHighBits = 0x8080808080808080ULL;

} // namespace

// The hot loop of validation. Most protocol and log text is ASCII, so runs of it are checked
// eight bytes at a time; multibyte sequences are checked in place without building code points.
// The byte ranges are those of utf8_decode (Unicode Table 3-7); tests and the utf8 fuzz target
// check that both agree.
std::size_t utf8_valid_prefix(std::string_view text) noexcept {
    const auto* const begin = reinterpret_cast<const unsigned char*>(text.data());
    const unsigned char* const end = begin + text.size();
    const unsigned char* p = begin;
    while (p != end) {
        while (end - p >= static_cast<std::ptrdiff_t>(sizeof(std::uint64_t))) {
            std::uint64_t word = 0;
            std::memcpy(&word, p, sizeof(word));
            if ((word & kHighBits) != 0) {
                break;
            }
            p += sizeof(word);
        }
        if (p == end) {
            break;
        }
        const unsigned char lead = *p;
        if (lead < 0x80) {
            ++p;
            continue;
        }
        std::ptrdiff_t continuation = 0;
        unsigned char low = 0x80;
        unsigned char high = 0xBF;
        if (lead < 0xC2) {
            break;
        }
        if (lead < 0xE0) {
            continuation = 1;
        } else if (lead < 0xF0) {
            continuation = 2;
            low = lead == 0xE0 ? 0xA0 : 0x80;
            high = lead == 0xED ? 0x9F : 0xBF;
        } else if (lead < 0xF5) {
            continuation = 3;
            low = lead == 0xF0 ? 0x90 : 0x80;
            high = lead == 0xF4 ? 0x8F : 0xBF;
        } else {
            break;
        }
        if (end - p <= continuation || p[1] < low || p[1] > high) {
            break;
        }
        bool valid = true;
        for (std::ptrdiff_t i = 2; i <= continuation; ++i) {
            valid = valid && (p[i] & 0xC0U) == 0x80U;
        }
        if (!valid) {
            break;
        }
        p += continuation + 1;
    }
    return static_cast<std::size_t>(p - begin);
}

bool Utf8Validator::keep_incomplete(std::string_view rest) noexcept {
    // A cut code point: a lead byte (C2..F4) and continuation bytes that fit it, fewer than it
    // needs. utf8_decode reports such a sequence as invalid with its whole length (it ran out),
    // and any other invalid start with a shorter maximal subpart.
    const auto lead = static_cast<unsigned char>(rest[0]);
    if (lead < 0xC2 || lead > 0xF4 || rest.size() >= kUtf8MaxSequenceSize ||
        utf8_decode(rest).size != rest.size()) {
        valid_ = false;
        return false;
    }
    std::ranges::copy(rest, pending_.begin());
    pending_size_ = static_cast<std::uint8_t>(rest.size());
    return true;
}

bool Utf8Validator::feed(std::string_view piece) noexcept {
    if (!valid_) {
        return false;
    }
    if (pending_size_ > 0) {
        // Complete the code point cut by the previous split with the start of this piece.
        std::array<char, 2 * kUtf8MaxSequenceSize> joined{};
        const std::size_t taken =
            std::min<std::size_t>(kUtf8MaxSequenceSize - pending_size_, piece.size());
        std::copy_n(pending_.begin(), pending_size_, joined.begin());
        std::copy_n(piece.begin(), taken, joined.begin() + pending_size_);
        const std::string_view view(joined.data(), pending_size_ + taken);
        const Utf8Decoded decoded = utf8_decode(view);
        if (!decoded.valid) {
            // Still cut (the piece was too short), or invalid.
            pending_size_ = 0;
            return keep_incomplete(view);
        }
        piece.remove_prefix(decoded.size - pending_size_);
        pending_size_ = 0;
    }
    const std::size_t valid = utf8_valid_prefix(piece);
    if (valid == piece.size()) {
        return true;
    }
    return keep_incomplete(piece.substr(valid));
}

void utf8_append_sanitized(std::string& out, std::string_view text) {
    constexpr std::string_view kReplacement = "\xEF\xBF\xBD";
    out.reserve(out.size() + text.size());
    while (!text.empty()) {
        const std::size_t valid = utf8_valid_prefix(text);
        out.append(text.substr(0, valid));
        text.remove_prefix(valid);
        if (!text.empty()) {
            out.append(kReplacement);
            text.remove_prefix(utf8_decode(text).size);
        }
    }
}

} // namespace degitx
