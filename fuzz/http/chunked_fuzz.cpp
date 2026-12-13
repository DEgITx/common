// The chunked decoder on arbitrary bytes after a fixed request head. The first byte picks a
// piece size; the rest is the body on the wire. Feeding it at once or in pieces reports the same
// events, and a body that decodes completely, encoded again with append_chunk() in other pieces,
// decodes to the same body and trailers.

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

constexpr std::string_view kHead =
    "POST /upload HTTP/1.1\r\nHost: example.com\r\nTransfer-Encoding: chunked\r\n\r\n";

struct Decoded {
    bool complete = false;
    std::string body;
    Headers trailers;
};

Decoded decode(std::string_view wire, const ParserLimits& limits) {
    RequestParser parser(limits);
    Decoded decoded;
    for (;;) {
        const degitx::Result<ParseResult> step = parser.parse(wire);
        if (!step || step->status == ParseStatus::need_more) {
            return decoded;
        }
        wire.remove_prefix(step->consumed);
        if (step->status == ParseStatus::body) {
            decoded.body.append(step->body);
        } else if (step->status == ParseStatus::complete) {
            decoded.complete = true;
            decoded.trailers = parser.trailers();
            return decoded;
        }
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::size_t piece = std::size_t{data[0]} + 1;
    const std::string wire =
        std::string(kHead).append(reinterpret_cast<const char*>(data + 1), size - 1);

    RequestParser whole(fuzz::kLimits);
    const std::string expected = fuzz::transcript(whole, wire, wire.size() + 1, false);
    RequestParser split(fuzz::kLimits);
    DEGITX_CHECK(fuzz::transcript(split, wire, piece, false) == expected);

    const Decoded decoded = decode(wire, fuzz::kLimits);
    if (!decoded.complete) {
        return 0;
    }
    std::string again(kHead);
    for (std::size_t offset = 0; offset < decoded.body.size(); offset += piece) {
        append_chunk(std::string_view(decoded.body).substr(offset, piece), again);
    }
    append_last_chunk(decoded.trailers, again);
    // Written trailers may be longer than received ones ("a:b" becomes "a: b").
    ParserLimits roomy = fuzz::kLimits;
    roomy.max_trailer_size = std::size_t{1} << 20U;
    const Decoded redecoded = decode(again, roomy);
    DEGITX_CHECK(redecoded.complete);
    DEGITX_CHECK(redecoded.body == decoded.body);
    DEGITX_CHECK(redecoded.trailers == decoded.trailers);
    return 0;
}
