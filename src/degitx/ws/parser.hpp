#pragma once

// ws::Parser: an incremental parser of WebSocket frames (RFC 6455 §5) for one direction of a
// connection.
//
//   ws::Parser parser(ws::Role::server);                    // reads what a client sends
//   while (true) {
//       DEGITX_TRY_ASSIGN(ws::ParseResult step, parser.parse(input));   // input: mutable
//       input = input.subspan(step.consumed);
//       switch (step.event) {
//       case ws::Event::need_more: ... read more, call again
//       case ws::Event::data:      ... step.payload, a piece of a message; step.last ends it
//       case ws::Event::ping: case ws::Event::pong: ... step.payload
//       case ws::Event::close:     ... step.close_code, step.close_reason; nothing follows
//       }
//   }
//
// The input may be split anywhere. Payloads are unmasked in place in the input, so parse()
// takes it mutable and a data piece is a view into it (no copy); a control frame's payload is
// kept in the parser until it is complete, and reported from there. Views are valid until the
// next call.
//
// A data message (text or binary) is reported as pieces: `first` on the first, `last` on the
// last (a message of zero bytes is one empty piece with both). Pieces follow the frames and
// the splits of the input; control frames may come between the pieces of a message, as the
// protocol allows.
//
// Checked, with the close code to send in brackets (error_close_code()):
//   - frames: RSV bits zero (no extension is negotiated), known opcodes, the masking that the
//     role requires (a server reads masked frames, a client unmasked ones), lengths in their
//     shortest form, control frames unfragmented and at most 125 bytes [1002];
//   - messages: continuation frames only inside a message, no new message inside one [1002];
//     total size within ParserLimits::max_message_size, checked from each frame header before
//     its payload arrives [1009];
//   - text messages and close reasons are UTF-8, checked as the bytes arrive: the parser fails
//     at the first byte that makes them invalid, even in the middle of a fragmented message
//     [1007]; close codes may be sent and a close payload is empty or holds a code [1002].
// Errors: Errc::protocol_error, Errc::limit_exceeded, Errc::data_corrupted (UTF-8). After an
// error, and after a close frame, parse() returns Errc::invalid_state until reset().
//
// Thread-safety: an object is used by one thread at a time.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/ws/frame.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace degitx::ws {

// Which end of the connection reads: a server reads the frames clients send (masked).
enum class Role : std::uint8_t {
    client,
    server,
};

enum class MessageType : std::uint8_t {
    text,
    binary,
};

struct ParserLimits {
    // The payload of a data message, all its frames together.
    std::uint64_t max_message_size = std::uint64_t{16} * 1024 * 1024;
};

enum class Event : std::uint8_t {
    need_more, // everything given was consumed; parse() wants more input
    data,      // `payload` is a piece of a data message
    ping,      // `payload` of a ping: answer with a pong carrying it
    pong,      // `payload` of a pong
    close,     // a close frame: `close_code` and `close_reason`
};

struct ParseResult {
    Event event = Event::need_more;
    // Bytes of the input used, frame headers included.
    std::size_t consumed = 0;
    std::string_view payload = {}; // NOLINT(readability-redundant-member-init)
    // For Event::data.
    MessageType type = MessageType::binary;
    bool first = false;
    bool last = false;
    // For Event::close: kCloseNoStatus (1005) when the frame has no code.
    std::uint16_t close_code = 0;
    std::string_view close_reason = {}; // NOLINT(readability-redundant-member-init)
};

class Parser {
public:
    explicit Parser(Role role, const ParserLimits& limits = {}) noexcept
        : limits_(limits), masked_(role == Role::server) {}

    // Parses from the start of `input`, unmasking payloads in place (see the file comment).
    [[nodiscard]] DEGITX_API Result<ParseResult> parse(std::span<char> input);
    [[nodiscard]] DEGITX_API Result<ParseResult> parse(std::span<std::byte> input);

    // Inside a data message: its first frame has been read, not its last.
    [[nodiscard]] bool in_message() const noexcept { return in_message_; }
    // After parse() failed: the close code to send before closing the connection (1002, 1007
    // or 1009); 0 if it has not failed since the last reset().
    [[nodiscard]] std::uint16_t error_close_code() const noexcept { return error_close_code_; }
    // Ready for a new connection.
    DEGITX_API void reset() noexcept;

private:
    enum class State : std::uint8_t {
        header,
        payload,
        closed,
        failed,
    };

    [[nodiscard]] DEGITX_API Result<ParseResult> step(std::span<char> input);
    // Checks the complete header in header_ and readies the payload.
    [[nodiscard]] DEGITX_API Status begin_frame();
    // The control frame in control_ is complete: unmasks, checks and reports it.
    [[nodiscard]] DEGITX_API Result<ParseResult> end_control();
    [[nodiscard]] DEGITX_API Error fail(Errc code, std::uint16_t close_code,
                                        std::string_view what) noexcept;

    ParserLimits limits_;
    bool masked_;
    State state_ = State::header;

    // The frame being read.
    std::array<char, kMaxHeaderSize> header_{};
    std::size_t header_size_ = 0;
    Opcode opcode_ = Opcode::continuation;
    bool fin_ = false;
    MaskKey mask_{};
    std::uint64_t length_ = 0;
    std::uint64_t remaining_ = 0;
    std::array<char, kMaxControlPayload> control_{};
    std::size_t control_size_ = 0;

    // The data message being read.
    bool in_message_ = false;
    bool first_piece_ = false; // its first piece is still to be reported
    MessageType type_ = MessageType::binary;
    std::uint64_t message_size_ = 0;
    Utf8Validator utf8_;

    std::uint16_t error_close_code_ = 0;
};

} // namespace degitx::ws
