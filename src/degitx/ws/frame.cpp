#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/ws/frame.hpp>

#include <cstring>

namespace degitx::ws {

std::size_t write_header(Opcode opcode, std::uint64_t size, const FrameOptions& options,
                         std::span<char, kMaxHeaderSize> out) noexcept {
    const auto byte = [](unsigned value) {
        return static_cast<char>(value & 0xFFU);
    };
    out[0] = byte((options.fin ? 0x80U : 0U) | static_cast<unsigned>(opcode));
    const unsigned mask_bit = options.mask ? 0x80U : 0U;
    std::size_t length = 2;
    // The shortest form of the length (RFC 6455 §5.2).
    if (size < 126) {
        out[1] = byte(mask_bit | static_cast<unsigned>(size));
    } else if (size <= 0xFFFF) {
        out[1] = byte(mask_bit | 126U);
        out[2] = byte(static_cast<unsigned>(size >> 8U));
        out[3] = byte(static_cast<unsigned>(size));
        length = 4;
    } else {
        out[1] = byte(mask_bit | 127U);
        for (std::size_t i = 0; i < 8; ++i) {
            out[2 + i] = byte(static_cast<unsigned>(size >> (8U * (7 - i))));
        }
        length = 10;
    }
    if (options.mask) {
        std::memcpy(out.data() + length, options.mask->data(), options.mask->size());
        length += options.mask->size();
    }
    return length;
}

void apply_mask(std::span<char> data, const MaskKey& key, std::uint64_t offset) noexcept {
    // The key repeated, starting at the byte that `offset` falls on, as an 8-byte word: the
    // bulk of the payload is masked a word at a time.
    std::array<std::byte, 8> pattern{};
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        pattern[i] = key[static_cast<std::size_t>((offset + i) % key.size())];
    }
    std::uint64_t word_mask = 0;
    std::memcpy(&word_mask, pattern.data(), sizeof(word_mask));
    char* p = data.data();
    std::size_t left = data.size();
    while (left >= sizeof(std::uint64_t)) {
        std::uint64_t word = 0;
        std::memcpy(&word, p, sizeof(word));
        word ^= word_mask;
        std::memcpy(p, &word, sizeof(word));
        p += sizeof(word);
        left -= sizeof(word);
    }
    for (std::size_t i = 0; i < left; ++i) {
        p[i] = static_cast<char>(static_cast<std::byte>(p[i]) ^ pattern[i]);
    }
}

void append_frame(std::string& out, Opcode opcode, std::string_view payload,
                  const FrameOptions& options) {
    DEGITX_ASSERT(!is_control(opcode) || (options.fin && payload.size() <= kMaxControlPayload));
    std::array<char, kMaxHeaderSize> header{};
    const std::size_t header_size = write_header(opcode, payload.size(), options, header);
    const std::size_t start = out.size();
    out.reserve(start + header_size + payload.size());
    out.append(header.data(), header_size);
    out.append(payload);
    if (options.mask) {
        apply_mask(std::span(out).subspan(start + header_size), *options.mask);
    }
}

Status append_close(std::string& out, std::uint16_t code, std::string_view reason,
                    std::optional<MaskKey> mask) {
    if (!is_valid_close_code(code)) {
        return Error{Errc::invalid_argument, "ws: the close code may not be sent"};
    }
    if (reason.size() > kMaxControlPayload - 2 || !utf8_is_valid(reason)) {
        return Error{Errc::invalid_argument, "ws: the close reason is too long or not UTF-8"};
    }
    std::array<char, kMaxControlPayload> payload{};
    payload[0] = static_cast<char>(code >> 8U);
    payload[1] = static_cast<char>(code & 0xFFU);
    if (!reason.empty()) { // an empty view may hold a null pointer, which memcpy may not get
        std::memcpy(payload.data() + 2, reason.data(), reason.size());
    }
    append_frame(out, Opcode::close, std::string_view(payload.data(), 2 + reason.size()),
                 {.mask = mask});
    return {};
}

} // namespace degitx::ws
