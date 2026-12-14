// ws::Parser: the events of frames and messages for every split of the input, and each rule of
// RFC 6455 §5 that a peer can break, with the close code to answer.

#include <degitx/ws/frame.hpp>
#include <degitx/ws/parser.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>

namespace degitx::ws {
namespace {

constexpr MaskKey kKey{std::byte{0x37}, std::byte{0xfa}, std::byte{0x21}, std::byte{0x3d}};

// Frames as `role` receives them: masked for a server.
std::string frame(Role role, Opcode opcode, std::string_view payload, bool fin = true) {
    std::string out;
    append_frame(out, opcode, payload,
                 {.fin = fin, .mask = role == Role::server ? std::optional(kKey) : std::nullopt});
    return out;
}

// Everything the parser reports for `wire` fed in pieces of `piece` bytes, as text; an error
// ends it with "error <code> <close code>".
std::string transcript(Role role, std::string wire, std::size_t piece,
                       const ParserLimits& limits = {}) {
    Parser parser(role, limits);
    std::string log;
    std::span<char> rest(wire);
    while (true) {
        std::span<char> chunk = rest.first(std::min(piece, rest.size()));
        rest = rest.subspan(chunk.size());
        while (true) {
            const Result<ParseResult> step = parser.parse(chunk);
            if (!step) {
                return log + std::format("error {} {}\n", to_string(step.error().code()),
                                         parser.error_close_code());
            }
            chunk = chunk.subspan(step->consumed);
            if (step->event == Event::need_more) {
                EXPECT_TRUE(chunk.empty());
                break;
            }
            switch (step->event) {
            case Event::data:
                log += std::format(
                    "{}{}{}:{}\n", step->type == MessageType::text ? "text" : "binary",
                    step->first ? " first" : "", step->last ? " last" : "", step->payload);
                break;
            case Event::ping:
                log += std::format("ping:{}\n", step->payload);
                break;
            case Event::pong:
                log += std::format("pong:{}\n", step->payload);
                break;
            case Event::close:
                // Nothing is read after a close frame.
                return log + std::format("close {}:{}\n", step->close_code, step->close_reason);
            case Event::need_more:
                break;
            }
        }
        if (rest.empty()) {
            return log;
        }
    }
}

// The transcript of `wire` read whole; reading it in pieces of every size from 1 byte must give
// the same, apart from how data is cut into pieces, so pieces are joined per message first.
std::string events(Role role, const std::string& wire, const ParserLimits& limits = {}) {
    const std::string whole = transcript(role, wire, wire.size() + 1, limits);
    for (std::size_t piece = 1; piece <= std::min<std::size_t>(wire.size(), 20); ++piece) {
        const std::string split = transcript(role, wire, piece, limits);
        // Data pieces differ with the split; the order of events, the errors and the payload
        // bytes do not. Compare with the data lines merged.
        const auto merged = [](const std::string& log) {
            std::string out;
            std::string data;
            std::size_t at = 0;
            while (at < log.size()) {
                const std::size_t end = log.find('\n', at);
                const std::string_view line(log.data() + at, end - at);
                at = end + 1;
                const std::size_t colon = line.find(':');
                if (line.starts_with("text") || line.starts_with("binary")) {
                    data += line.substr(colon + 1);
                    if (line.find(" last") < colon) {
                        out += std::format("message:{}\n", data);
                        data.clear();
                    }
                } else {
                    out += line;
                    out += '\n';
                }
            }
            return out;
        };
        EXPECT_EQ(merged(split), merged(whole)) << "pieces of " << piece;
    }
    return whole;
}

TEST(ParserTest, SingleFrames) {
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::text, "Hello")),
              "text first last:Hello\n");
    EXPECT_EQ(events(Role::server, frame(Role::server, Opcode::text, "Hello")),
              "text first last:Hello\n");
    EXPECT_EQ(events(Role::server, frame(Role::server, Opcode::binary, "\x01\x02")),
              "binary first last:\x01\x02\n");
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::text, "")), "text first last:\n");
    const std::string big(70000, 'b');
    EXPECT_EQ(transcript(Role::server, frame(Role::server, Opcode::binary, big), 1 << 20),
              "binary first last:" + big + "\n");
}

TEST(ParserTest, FragmentedMessagesWithControlFramesBetween) {
    const std::string wire = frame(Role::server, Opcode::text, "Hel", false) +
                             frame(Role::server, Opcode::ping, "are you there") +
                             frame(Role::server, Opcode::continuation, "", false) +
                             frame(Role::server, Opcode::continuation, "lo") +
                             frame(Role::server, Opcode::pong, "") +
                             frame(Role::server, Opcode::binary, "", false) +
                             frame(Role::server, Opcode::continuation, "");
    EXPECT_EQ(events(Role::server, wire), "text first:Hel\n"
                                          "ping:are you there\n"
                                          "text last:lo\n"
                                          "pong:\n"
                                          "binary first last:\n");
}

TEST(ParserTest, TextIsCheckedAsItArrives) {
    // A euro sign cut between two frames is fine.
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::text, "5 \xE2\x82", false) +
                                       frame(Role::client, Opcode::continuation, "\xAC")),
              "text first:5 \xE2\x82\ntext last:\xAC\n");
    // An invalid byte fails at once, before the message ends.
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::text, "ok\xFF", false)),
              "error data corrupted 1007\n");
    // A message that ends inside a code point.
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::text, "5 \xE2\x82")),
              "error data corrupted 1007\n");
    // Binary messages are not checked.
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::binary, "\xFF")),
              "binary first last:\xFF\n");
}

TEST(ParserTest, CloseFrames) {
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::close, "")), "close 1005:\n");
    std::string close;
    ASSERT_TRUE(append_close(close, kCloseGoingAway, "restart"));
    EXPECT_EQ(events(Role::client, close), "close 1001:restart\n");
    // Nothing is read after a close frame.
    Parser parser(Role::client);
    std::string wire = close + frame(Role::client, Opcode::text, "late");
    const Result<ParseResult> first = parser.parse(std::span(wire));
    ASSERT_TRUE(first);
    EXPECT_EQ(first->event, Event::close);
    EXPECT_EQ(first->consumed, close.size());
    EXPECT_EQ(parser.parse(std::span(wire).subspan(first->consumed)).error().code(),
              Errc::invalid_state);

    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::close, "\x03")),
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::close, "\x03\xED")), // 1005
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::close, "\x03\xE8\xFF")),
              "error data corrupted 1007\n");
}

TEST(ParserTest, FrameRules) {
    const auto with_first_byte = [](std::string wire, int byte) {
        wire[0] = static_cast<char>(byte);
        return wire;
    };
    const std::string text = frame(Role::client, Opcode::text, "x");
    EXPECT_EQ(events(Role::client, with_first_byte(text, 0xC1)), "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, with_first_byte(text, 0x91)), "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, with_first_byte(text, 0x83)), "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, with_first_byte(text, 0x8B)), "error protocol error 1002\n");
    // Masking must match the role.
    EXPECT_EQ(events(Role::server, frame(Role::client, Opcode::text, "x")),
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, frame(Role::server, Opcode::text, "x")),
              "error protocol error 1002\n");
    // Lengths in their shortest form only.
    EXPECT_EQ(events(Role::client, std::string("\x82\x7E\x00\x7D", 4) + std::string(125, 'x')),
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, std::string("\x82\x7F\x00\x00\x00\x00\x00\x00\xFF\xFF", 10) +
                                       std::string(65535, 'x')),
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, std::string("\x82\x7F\x80\x00\x00\x00\x00\x00\x00\x00", 10)),
              "error protocol error 1002\n");
    // Control frames: whole and short.
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::ping, "p").replace(0, 1, "\x09")),
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, std::string("\x89\x7E\x00\x7E", 4) + std::string(126, 'p')),
              "error protocol error 1002\n");
}

TEST(ParserTest, MessageRules) {
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::continuation, "x")),
              "error protocol error 1002\n");
    EXPECT_EQ(events(Role::client, frame(Role::client, Opcode::text, "a", false) +
                                       frame(Role::client, Opcode::binary, "b")),
              "text first:a\nerror protocol error 1002\n");
    // The size limit counts every frame of a message, and is checked from the header.
    const ParserLimits limits{.max_message_size = 10};
    EXPECT_EQ(
        events(Role::client, frame(Role::client, Opcode::binary, std::string(10, 'x')), limits),
        "binary first last:xxxxxxxxxx\n");
    EXPECT_EQ(events(Role::client,
                     frame(Role::client, Opcode::binary, "123456", false) +
                         frame(Role::client, Opcode::continuation, "12345"),
                     limits),
              "binary first:123456\nerror limit exceeded 1009\n");
    EXPECT_EQ(transcript(Role::client, std::string("\x82\x7F\x00\x00\x00\x01\x00\x00\x00\x00", 10),
                         100, limits),
              "error limit exceeded 1009\n");
}

TEST(ParserTest, ErrorsStickUntilReset) {
    Parser parser(Role::client);
    std::string bad = frame(Role::client, Opcode::continuation, "x");
    EXPECT_EQ(parser.parse(std::span(bad)).error().code(), Errc::protocol_error);
    EXPECT_EQ(parser.error_close_code(), kCloseProtocolError);
    std::string good = frame(Role::client, Opcode::text, "x");
    EXPECT_EQ(parser.parse(std::span(good)).error().code(), Errc::invalid_state);
    parser.reset();
    EXPECT_EQ(parser.error_close_code(), 0);
    const Result<ParseResult> step = parser.parse(std::as_writable_bytes(std::span(good)));
    ASSERT_TRUE(step);
    EXPECT_EQ(step->payload, "x");
    EXPECT_FALSE(parser.in_message());
}

TEST(ParserTest, EmptyInputsAnywhere) {
    // An empty input (a null pointer, as from an unallocated buffer) between the header and the
    // payload of a control frame: regression for memcpy from a null pointer (UBSan).
    Parser parser(Role::client);
    std::string ping = frame(Role::client, Opcode::ping, "hi");
    Result<ParseResult> step = parser.parse(std::span(ping).first(2));
    ASSERT_TRUE(step);
    EXPECT_EQ(step->event, Event::need_more);
    step = parser.parse(std::span<char>{});
    ASSERT_TRUE(step);
    EXPECT_EQ(step->event, Event::need_more);
    EXPECT_EQ(step->consumed, 0U);
    step = parser.parse(std::span(ping).subspan(2));
    ASSERT_TRUE(step);
    EXPECT_EQ(step->event, Event::ping);
    EXPECT_EQ(step->payload, "hi");
}

} // namespace
} // namespace degitx::ws
