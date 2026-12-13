// Inflater on untrusted data, and round trips through Deflater:
//   - arbitrary input in every format either decompresses or fails cleanly, never produces more
//     than the limit, and gives the same result whether fed at once or in two pieces;
//   - whatever is compressed (any format, level, split and flush) decompresses back.
// The first byte chooses the options; the rest is the data.

#include <degitx/compress/compress.hpp>
#include <degitx/core/assert.hpp>

#include <fuzz_target.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {

using degitx::Result;
using degitx::compress::Format;

constexpr Format kFormats[] = {Format::raw, Format::zlib, Format::gzip, Format::detect};

void check_inflate(std::string_view data, Format format, std::size_t limit, std::size_t split) {
    const degitx::compress::DecompressOptions options{.format = format, .max_output = limit};
    const Result<std::string> whole = degitx::compress::decompress(data, options);
    if (whole) {
        DEGITX_CHECK(whole->size() <= limit);
    }

    degitx::compress::Inflater inflater = degitx::compress::Inflater::create(options).value();
    std::string out;
    const bool ok = inflater.write(data.substr(0, split), out).has_value() &&
                    inflater.write(data.substr(split), out).has_value() &&
                    inflater.finish().has_value();
    DEGITX_CHECK(out.size() <= limit + 1);
    DEGITX_CHECK_MSG(ok == whole.has_value(), "split at {} changes the outcome", split);
    if (ok) {
        DEGITX_CHECK(out == *whole);
    }
}

void check_round_trip(std::string_view data, std::uint8_t selector, std::size_t split) {
    const Format format = kFormats[selector % 3];
    const int level = (selector >> 2U) % 10;
    const Result<std::string> packed =
        degitx::compress::compress(data, {.format = format, .level = level});
    DEGITX_CHECK(packed.has_value());
    DEGITX_CHECK(degitx::compress::decompress(*packed, {.format = format}).value() == data);

    degitx::compress::Deflater deflater =
        degitx::compress::Deflater::create({.format = format, .level = level}).value();
    std::string streamed;
    DEGITX_CHECK(deflater.write(data.substr(0, split), streamed).has_value());
    DEGITX_CHECK(deflater.flush(streamed).has_value());
    DEGITX_CHECK(deflater.write(data.substr(split), streamed).has_value());
    DEGITX_CHECK(deflater.finish(streamed).has_value());
    DEGITX_CHECK(degitx::compress::decompress(streamed, {.format = format}).value() == data);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::uint8_t selector = data[0];
    const std::string_view payload(reinterpret_cast<const char*>(data + 1), size - 1);
    const std::size_t split =
        payload.empty() ? 0 : (std::size_t{selector} * 131U) % (payload.size() + 1);
    // A small limit exercises the bomb check; a large one lets real streams through.
    const std::size_t limit = (selector & 0x80U) != 0 ? std::size_t{1} << 20U : 1000;
    for (const Format format : kFormats) {
        check_inflate(payload, format, limit, split);
    }
    check_round_trip(payload, selector, split);
    return 0;
}
