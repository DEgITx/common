#include <degitx/core/assert.hpp>
#include <degitx/ws/parser.hpp>

#include <algorithm>
#include <cstring>

namespace degitx::ws {
namespace {

[[nodiscard]] constexpr bool known_opcode(unsigned opcode) noexcept {
    return opcode <= 0x2 || (opcode >= 0x8 && opcode <= 0xA);
}

// The header length that its second byte announces.
[[nodiscard]] constexpr std::size_t header_length(char second) noexcept {
    const auto byte = static_cast<unsigned char>(second);
    const unsigned length = byte & 0x7FU;
    std::size_t size = (byte & 0x80U) != 0 ? 2 + 4 : 2;
    if (length == 126) {
        size += 2;
    } else if (length == 127) {
        size += 8;
    }
    return size;
}

} // namespace

Result<ParseResult> Parser::parse(std::span<char> input) {
    if (state_ == State::closed || state_ == State::failed) {
        return Error{Errc::invalid_state, state_ == State::closed
                                              ? "ws: the peer closed the connection"
                                              : "ws: the parser failed earlier"};
    }
    return step(input);
}

Result<ParseResult> Parser::parse(std::span<std::byte> input) {
    return parse(std::span(reinterpret_cast<char*>(input.data()), input.size()));
}

void Parser::reset() noexcept {
    state_ = State::header;
    header_size_ = 0;
    control_size_ = 0;
    in_message_ = false;
    first_piece_ = false;
    message_size_ = 0;
    utf8_.reset();
    error_close_code_ = 0;
}

Error Parser::fail(Errc code, std::uint16_t close_code, std::string_view what) noexcept {
    state_ = State::failed;
    error_close_code_ = close_code;
    return Error{code, what};
}

Result<ParseResult> Parser::step(std::span<char> input) {
    std::size_t used = 0;
    while (true) {
        if (state_ == State::header) {
            // The header is copied (at most 14 bytes), so it may arrive split anywhere.
            while (header_size_ < 2 || header_size_ < header_length(header_[1])) {
                if (used == input.size()) {
                    return ParseResult{.consumed = used};
                }
                const std::size_t want =
                    (header_size_ < 2 ? 2 : header_length(header_[1])) - header_size_;
                const std::size_t n = std::min(want, input.size() - used);
                std::memcpy(header_.data() + header_size_, input.data() + used, n);
                header_size_ += n;
                used += n;
            }
            DEGITX_TRY(begin_frame());
            state_ = State::payload;
        }

        const std::span<char> rest = input.subspan(used);
        const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(remaining_, rest.size()));
        const std::span<char> piece = rest.first(n);
        const std::uint64_t offset = length_ - remaining_;
        remaining_ -= n;
        used += n;
        const bool frame_end = remaining_ == 0;
        if (frame_end) {
            state_ = State::header;
            header_size_ = 0;
        }

        if (is_control(opcode_)) {
            if (n > 0) { // an empty input may hold a null pointer, which memcpy may not get
                std::memcpy(control_.data() + control_size_, piece.data(), n);
                control_size_ += n;
            }
            if (!frame_end) {
                return ParseResult{.consumed = used};
            }
            DEGITX_TRY_ASSIGN(ParseResult control, end_control());
            control.consumed = used;
            return control;
        }

        const bool message_end = frame_end && fin_;
        if (n == 0 && !message_end) {
            if (frame_end) {
                continue; // an empty frame inside a message: nothing to report
            }
            return ParseResult{.consumed = used};
        }
        if (masked_) {
            apply_mask(piece, mask_, offset);
        }
        const std::string_view text(piece.data(), piece.size());
        if (type_ == MessageType::text &&
            (!utf8_.feed(text) || (message_end && !utf8_.complete()))) {
            return fail(Errc::data_corrupted, kCloseInvalidPayload,
                        "ws: a text message is not UTF-8");
        }
        ParseResult result{.event = Event::data,
                           .consumed = used,
                           .payload = text,
                           .type = type_,
                           .first = first_piece_,
                           .last = message_end};
        first_piece_ = false;
        if (message_end) {
            in_message_ = false;
        }
        return result;
    }
}

Status Parser::begin_frame() {
    const auto first = static_cast<unsigned char>(header_[0]);
    const auto second = static_cast<unsigned char>(header_[1]);
    if ((first & 0x70U) != 0) {
        return fail(Errc::protocol_error, kCloseProtocolError,
                    "ws: reserved bits are set (no extension was negotiated)");
    }
    const unsigned opcode = first & 0x0FU;
    if (!known_opcode(opcode)) {
        return fail(Errc::protocol_error, kCloseProtocolError, "ws: unknown opcode");
    }
    opcode_ = static_cast<Opcode>(opcode);
    fin_ = (first & 0x80U) != 0;
    if (((second & 0x80U) != 0) != masked_) {
        return fail(Errc::protocol_error, kCloseProtocolError,
                    masked_ ? "ws: a client frame is not masked" : "ws: a server frame is masked");
    }

    std::size_t at = 2;
    const unsigned short_length = second & 0x7FU;
    if (short_length < 126) {
        length_ = short_length;
    } else {
        const std::size_t bytes = short_length == 126 ? 2 : 8;
        length_ = 0;
        for (std::size_t i = 0; i < bytes; ++i) {
            length_ = (length_ << 8U) | static_cast<unsigned char>(header_[at + i]);
        }
        at += bytes;
        const bool shortest = short_length == 126 ? length_ >= 126 : length_ > 0xFFFF;
        if (!shortest || (length_ >> 63U) != 0) {
            return fail(Errc::protocol_error, kCloseProtocolError,
                        "ws: a frame length is not in its shortest form");
        }
    }
    if (masked_) {
        std::memcpy(mask_.data(), header_.data() + at, mask_.size());
    }

    if (is_control(opcode_)) {
        if (!fin_ || length_ > kMaxControlPayload) {
            return fail(Errc::protocol_error, kCloseProtocolError,
                        "ws: a control frame is fragmented or longer than 125 bytes");
        }
        control_size_ = 0;
    } else if (opcode_ == Opcode::continuation) {
        if (!in_message_) {
            return fail(Errc::protocol_error, kCloseProtocolError,
                        "ws: a continuation frame outside a message");
        }
    } else {
        if (in_message_) {
            return fail(Errc::protocol_error, kCloseProtocolError,
                        "ws: a new message inside a fragmented one");
        }
        in_message_ = true;
        first_piece_ = true;
        type_ = opcode_ == Opcode::text ? MessageType::text : MessageType::binary;
        message_size_ = 0;
        utf8_.reset();
    }
    if (!is_control(opcode_)) {
        if (length_ > limits_.max_message_size - message_size_) {
            return fail(Errc::limit_exceeded, kCloseMessageTooBig, "ws: the message is too large");
        }
        message_size_ += length_;
    }
    remaining_ = length_;
    return {};
}

Result<ParseResult> Parser::end_control() {
    const std::span<char> payload(control_.data(), control_size_);
    if (masked_) {
        apply_mask(payload, mask_);
    }
    const std::string_view text(payload.data(), payload.size());
    switch (opcode_) {
    case Opcode::ping:
        return ParseResult{.event = Event::ping, .payload = text};
    case Opcode::pong:
        return ParseResult{.event = Event::pong, .payload = text};
    case Opcode::close: {
        ParseResult result{.event = Event::close, .payload = text, .close_code = kCloseNoStatus};
        if (text.size() == 1) {
            return fail(Errc::protocol_error, kCloseProtocolError,
                        "ws: a close frame with a one-byte payload");
        }
        if (text.size() >= 2) {
            result.close_code = static_cast<std::uint16_t>(
                (static_cast<unsigned char>(text[0]) << 8U) | static_cast<unsigned char>(text[1]));
            if (!is_valid_close_code(result.close_code)) {
                return fail(Errc::protocol_error, kCloseProtocolError,
                            "ws: a close frame with an invalid code");
            }
            result.close_reason = text.substr(2);
            if (!utf8_is_valid(result.close_reason)) {
                return fail(Errc::data_corrupted, kCloseInvalidPayload,
                            "ws: a close reason is not UTF-8");
            }
        }
        state_ = State::closed;
        return result;
    }
    case Opcode::continuation:
    case Opcode::text:
    case Opcode::binary:
        break;
    }
    DEGITX_UNREACHABLE();
}

} // namespace degitx::ws
