// RequestParser on arbitrary bytes: the first byte picks a piece size, the rest is the wire.
// Feeding the wire at once or in pieces reports the same events; every request parsed can be
// written by append_head() and parses back to the same request.

#include <degitx/core/assert.hpp>
#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "http/transcript.hpp"

namespace {

using namespace degitx::http;

void check_round_trip(const Request& request) {
    std::string wire;
    DEGITX_CHECK(append_head(request, wire).has_value());
    RequestParser parser(ParserLimits{.max_head_size = 1U << 20U, .max_header_count = 1U << 20U});
    const degitx::Result<ParseResult> step = parser.parse(wire);
    DEGITX_CHECK(step.has_value() && step->status == ParseStatus::head);
    DEGITX_CHECK(step->consumed == wire.size());
    const Request& again = parser.request();
    DEGITX_CHECK(again.method == request.method);
    DEGITX_CHECK(again.target == request.target);
    DEGITX_CHECK(again.version == request.version);
    DEGITX_CHECK(again.headers == request.headers);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::size_t piece = std::size_t{data[0]} + 1;
    const std::string_view wire(reinterpret_cast<const char*>(data + 1), size - 1);

    RequestParser whole(fuzz::kLimits);
    const std::string expected = fuzz::transcript(whole, wire, wire.size() + 1, true);
    RequestParser split(fuzz::kLimits);
    DEGITX_CHECK(fuzz::transcript(split, wire, piece, true) == expected);

    // Every head, written and parsed again.
    RequestParser parser(fuzz::kLimits);
    std::string_view rest = wire;
    for (;;) {
        const degitx::Result<ParseResult> step = parser.parse(rest);
        if (!step || step->status == ParseStatus::need_more) {
            break;
        }
        rest.remove_prefix(step->consumed);
        if (step->status == ParseStatus::head) {
            check_round_trip(parser.request());
        }
    }
    return 0;
}
