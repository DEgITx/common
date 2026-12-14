// ws::Parser on arbitrary bytes. The first byte picks a piece size, the second the role (which
// decides masking) and a message size limit; the rest is the wire. Feeding it at once or in
// pieces reports the same messages, control frames and error; every error names its close code;
// text messages are UTF-8; and what was parsed, written again as frames, parses to the same.

#include <degitx/core/assert.hpp>
#include <degitx/core/utf8.hpp>
#include <degitx/ws/frame.hpp>
#include <degitx/ws/parser.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace degitx::ws;

// What a run reports: whole messages and control frames, then an error if any.
struct Item {
    Event event = Event::need_more;
    MessageType type = MessageType::binary;
    std::string payload;
    std::uint16_t close_code = 0;

    friend bool operator==(const Item&, const Item&) = default;
};

struct Run {
    std::vector<Item> items;
    std::optional<degitx::Errc> error;
    std::uint16_t error_close_code = 0;

    friend bool operator==(const Run&, const Run&) = default;
};

Run parse_all(Role role, std::string wire, std::size_t piece, const ParserLimits& limits) {
    DEGITX_CHECK(piece > 0);
    Parser parser(role, limits);
    Run run;
    std::string message;
    std::span<char> rest(wire);
    while (!rest.empty()) {
        std::span<char> chunk = rest.first(std::min(piece, rest.size()));
        rest = rest.subspan(chunk.size());
        while (true) {
            const degitx::Result<ParseResult> step = parser.parse(chunk);
            if (!step) {
                run.error = step.error().code();
                run.error_close_code = parser.error_close_code();
                return run;
            }
            DEGITX_CHECK(step->consumed <= chunk.size());
            chunk = chunk.subspan(step->consumed);
            if (step->event == Event::need_more) {
                DEGITX_CHECK(chunk.empty());
                break;
            }
            if (step->event == Event::data) {
                DEGITX_CHECK(step->first == message.empty());
                message.append(step->payload);
                DEGITX_CHECK(message.size() <= limits.max_message_size);
                if (step->last) {
                    DEGITX_CHECK(step->type == MessageType::binary ||
                                 degitx::utf8_is_valid(message));
                    run.items.push_back(
                        {.event = Event::data, .type = step->type, .payload = std::move(message)});
                    message.clear();
                }
                continue;
            }
            DEGITX_CHECK(step->payload.size() <= kMaxControlPayload);
            run.items.push_back(
                {.event = step->event,
                 .payload =
                     std::string(step->event == Event::close ? step->close_reason : step->payload),
                 .close_code = step->close_code});
            if (step->event == Event::close) {
                return run; // nothing is read after a close frame
            }
        }
    }
    return run;
}

// The items written again as frames: messages fragmented in two, as the role's peer sends them.
std::string rewrite(const std::vector<Item>& items, Role role) {
    const std::optional<MaskKey> mask =
        role == Role::server
            ? std::optional(MaskKey{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}})
            : std::nullopt;
    std::string out;
    for (const Item& item : items) {
        switch (item.event) {
        case Event::data: {
            const std::string_view payload = item.payload;
            const std::size_t half = payload.size() / 2;
            append_frame(out, item.type == MessageType::text ? Opcode::text : Opcode::binary,
                         payload.substr(0, half), {.fin = false, .mask = mask});
            append_frame(out, Opcode::continuation, payload.substr(half), {.mask = mask});
            break;
        }
        case Event::ping:
        case Event::pong:
            append_frame(out, item.event == Event::ping ? Opcode::ping : Opcode::pong, item.payload,
                         {.mask = mask});
            break;
        case Event::close:
            if (item.close_code == kCloseNoStatus) {
                append_frame(out, Opcode::close, {}, {.mask = mask});
            } else {
                DEGITX_CHECK(append_close(out, item.close_code, item.payload, mask).has_value());
            }
            break;
        case Event::need_more:
            DEGITX_UNREACHABLE();
        }
    }
    return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 2) {
        return 0;
    }
    const std::size_t piece = std::size_t{data[0]} + 1;
    const Role role = (data[1] & 1U) != 0 ? Role::server : Role::client;
    const ParserLimits limits{.max_message_size = std::uint64_t{data[1]} / 2 * 64};
    const std::string wire(reinterpret_cast<const char*>(data + 2), size - 2);

    const Run whole = parse_all(role, wire, wire.size() + 1, limits);
    const Run split = parse_all(role, wire, piece, limits);
    DEGITX_CHECK(split == whole);
    if (whole.error) {
        const degitx::Errc code = *whole.error;
        DEGITX_CHECK((code == degitx::Errc::protocol_error &&
                      whole.error_close_code == kCloseProtocolError) ||
                     (code == degitx::Errc::data_corrupted &&
                      whole.error_close_code == kCloseInvalidPayload) ||
                     (code == degitx::Errc::limit_exceeded &&
                      whole.error_close_code == kCloseMessageTooBig));
    }

    const std::string again = rewrite(whole.items, role);
    const Run reparsed = parse_all(role, again, again.size() + 1, limits);
    DEGITX_CHECK(!reparsed.error && reparsed.items == whole.items);
    return 0;
}
