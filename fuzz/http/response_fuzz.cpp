// ResponseParser on arbitrary bytes. The first byte picks a piece size, the second the request
// method (GET, HEAD or CONNECT) and whether the connection closes after the input; the rest is the
// wire. Feeding it at once or in pieces reports the same events; every response parsed can be
// written by append_head() and parses back to the same response.

#include <degitx/core/assert.hpp>
#include <degitx/http/message.hpp>
#include <degitx/http/parser.hpp>

#include <fuzz_target.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "http/transcript.hpp"

namespace {

using namespace degitx::http;

// Framing depends on the request (CONNECT, HEAD), so the same method parses it back.
void check_round_trip(const Response& response, std::string_view method) {
    std::string wire;
    DEGITX_CHECK(append_head(response, wire).has_value());
    ResponseParser parser(ParserLimits{.max_head_size = 1U << 20U, .max_header_count = 1U << 20U});
    parser.set_request_method(method);
    const degitx::Result<ParseResult> step = parser.parse(wire);
    DEGITX_CHECK(step.has_value() && step->status == ParseStatus::head);
    DEGITX_CHECK(step->consumed == wire.size());
    const Response& again = parser.response();
    DEGITX_CHECK(again.status == response.status);
    // An empty reason is written as the standard one.
    DEGITX_CHECK(again.reason == (response.reason.empty() ? reason_phrase(response.status)
                                                          : std::string_view(response.reason)));
    DEGITX_CHECK(again.version == response.version);
    DEGITX_CHECK(again.headers == response.headers);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 2) {
        return 0;
    }
    const std::size_t piece = std::size_t{data[0]} + 1;
    constexpr std::array<std::string_view, 3> kMethods{"GET", "HEAD", "CONNECT"};
    const std::string_view method = kMethods[data[1] % kMethods.size()];
    const bool finish = (data[1] & 0x80U) != 0;
    const std::string_view wire(reinterpret_cast<const char*>(data + 2), size - 2);

    ResponseParser whole(fuzz::kLimits);
    whole.set_request_method(method);
    const std::string expected = fuzz::transcript(whole, wire, wire.size() + 1, finish);
    ResponseParser split(fuzz::kLimits);
    split.set_request_method(method);
    DEGITX_CHECK(fuzz::transcript(split, wire, piece, finish) == expected);

    ResponseParser parser(fuzz::kLimits);
    parser.set_request_method(method);
    std::string_view rest = wire;
    while (!parser.upgraded()) {
        const degitx::Result<ParseResult> step = parser.parse(rest);
        if (!step || step->status == ParseStatus::need_more) {
            break;
        }
        rest.remove_prefix(step->consumed);
        if (step->status == ParseStatus::head) {
            check_round_trip(parser.response(), method);
        }
    }
    return 0;
}
