// degitx::compress costs, against zlib called directly as the baseline (the same library, so
// the difference is the wrapper: output growth, limits, format detection).
//
//   decompress / zlib_inflate      gzip of 1 MiB of text-like data, one shot (output bytes/s);
//   compress / zlib_deflate        the same text to gzip at level 6 (input bytes/s);
//   compress_level1                level 1, the fast setting for bulk HTTP responses;
//   message_flush                  a 200-byte message written and flushed on a long-lived
//                                  Deflater, as permessage-deflate does (per message);
//   inflate_stream_4k              the gzip text fed to an Inflater in 4 KiB reads.

#include <degitx/compress/compress.hpp>

#include <benchmark/benchmark.h>

#define ZLIB_CONST
#include <zlib.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::compress {
namespace {

std::string make_text(std::size_t size) {
    static constexpr std::string_view kWords[] = {"item",     "title", "<p>", "the", "feed", "news",
                                                  "\"url\":", "2026",  "of",  "a",   "\n"};
    std::string text;
    std::uint32_t state = 12345;
    while (text.size() < size) {
        state = (state * 1103515245U) + 12345U;
        text += kWords[(state >> 16U) % std::size(kWords)];
        text += ' ';
    }
    text.resize(size);
    return text;
}

const std::string& text() {
    static const std::string value = make_text(std::size_t{1} << 20U);
    return value;
}

const std::string& packed() {
    static const std::string value = compress(text()).value();
    return value;
}

void set_bytes(benchmark::State& state, std::size_t bytes) {
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(bytes));
}

void BM_decompress(benchmark::State& state) {
    for (auto _ : state) {
        Result<std::string> out = decompress(packed());
        benchmark::DoNotOptimize(out);
    }
    set_bytes(state, text().size());
}
BENCHMARK(BM_decompress);

void BM_zlib_inflate(benchmark::State& state) {
    std::string out(text().size(), '\0');
    for (auto _ : state) {
        z_stream stream{};
        inflateInit2_(&stream, 15 + 16, ZLIB_VERSION, static_cast<int>(sizeof(z_stream)));
        stream.next_in = reinterpret_cast<const Bytef*>(packed().data());
        stream.avail_in = static_cast<uInt>(packed().size());
        stream.next_out = reinterpret_cast<Bytef*>(out.data());
        stream.avail_out = static_cast<uInt>(out.size());
        int code = inflate(&stream, Z_FINISH);
        inflateEnd(&stream);
        benchmark::DoNotOptimize(code);
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, text().size());
}
BENCHMARK(BM_zlib_inflate);

void BM_compress(benchmark::State& state) {
    for (auto _ : state) {
        Result<std::string> out = compress(text());
        benchmark::DoNotOptimize(out);
    }
    set_bytes(state, text().size());
}
BENCHMARK(BM_compress);

void BM_zlib_deflate(benchmark::State& state) {
    std::string out;
    for (auto _ : state) {
        z_stream stream{};
        deflateInit2_(&stream, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY, ZLIB_VERSION,
                      static_cast<int>(sizeof(z_stream)));
        out.resize(deflateBound(&stream, static_cast<uLong>(text().size())));
        stream.next_in = reinterpret_cast<const Bytef*>(text().data());
        stream.avail_in = static_cast<uInt>(text().size());
        stream.next_out = reinterpret_cast<Bytef*>(out.data());
        stream.avail_out = static_cast<uInt>(out.size());
        int code = deflate(&stream, Z_FINISH);
        deflateEnd(&stream);
        benchmark::DoNotOptimize(code);
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, text().size());
}
BENCHMARK(BM_zlib_deflate);

void BM_compress_level1(benchmark::State& state) {
    for (auto _ : state) {
        Result<std::string> out = compress(text(), {.level = 1});
        benchmark::DoNotOptimize(out);
    }
    set_bytes(state, text().size());
}
BENCHMARK(BM_compress_level1);

void BM_message_flush(benchmark::State& state) {
    Deflater deflater = Deflater::create({.format = Format::raw}).value();
    const std::string_view message = std::string_view{text()}.substr(1000, 200);
    std::string out;
    for (auto _ : state) {
        out.clear();
        Status written = deflater.write(message, out);
        Status flushed = deflater.flush(out);
        benchmark::DoNotOptimize(written);
        benchmark::DoNotOptimize(flushed);
    }
}
BENCHMARK(BM_message_flush);

void BM_inflate_stream_4k(benchmark::State& state) {
    std::string out;
    out.reserve(text().size());
    for (auto _ : state) {
        Inflater inflater = Inflater::create().value();
        out.clear();
        const std::string_view input = packed();
        for (std::size_t i = 0; i < input.size(); i += 4096) {
            Status status = inflater.write(input.substr(i, 4096), out);
            benchmark::DoNotOptimize(status);
        }
        benchmark::DoNotOptimize(out.data());
    }
    set_bytes(state, text().size());
}
BENCHMARK(BM_inflate_stream_4k);

} // namespace
} // namespace degitx::compress
