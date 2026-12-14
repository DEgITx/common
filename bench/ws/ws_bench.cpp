// degitx::ws frame costs.
//
//   encode_frame        append_frame() of a 100-byte text message, unmasked (a server's, the
//                       bytes a broadcast encodes once), into a reused string
//   apply_mask          masking 64 KiB (what a client does to every payload, a server to every
//                       payload it reads)
//   parse_masked_64k    a server parsing one masked 64 KiB binary frame: unmasking in place
//   parse_text_small    a client parsing 1000 unmasked 100-byte text messages (mixed UTF-8):
//                       frame headers and incremental UTF-8 validation

#include <degitx/ws/frame.hpp>
#include <degitx/ws/parser.hpp>

#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace degitx::ws {
namespace {

constexpr MaskKey kKey{std::byte{0x37}, std::byte{0xfa}, std::byte{0x21}, std::byte{0x3d}};

// 100 bytes of text with Cyrillic and a euro sign among ASCII.
std::string message_text() {
    std::string text =
        "news: \xD0\x9D\xD0\xBE\xD0\xB2\xD0\xBE\xD1\x81\xD1\x82\xD0\xB8 \xE2\x82\xAC ";
    while (text.size() < 100) {
        text.push_back(static_cast<char>('a' + text.size() % 26));
    }
    return text;
}

void BM_encode_frame(benchmark::State& state) {
    const std::string text = message_text();
    std::string out;
    for (auto _ : state) {
        out.clear();
        append_frame(out, Opcode::text, text);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_encode_frame);

void BM_apply_mask(benchmark::State& state) {
    std::string data(std::size_t{64} * 1024, 'x');
    for (auto _ : state) {
        apply_mask(data, kKey);
        benchmark::DoNotOptimize(data.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(data.size()));
}
BENCHMARK(BM_apply_mask);

void BM_parse_masked_64k(benchmark::State& state) {
    std::string wire;
    append_frame(wire, Opcode::binary, std::string(std::size_t{64} * 1024, 'x'), {.mask = kKey});
    Parser parser(Role::server);
    for (auto _ : state) {
        // Unmasking twice restores the input, so the same bytes are parsed every time.
        parser.reset();
        const Result<ParseResult> step = parser.parse(std::span(wire));
        if (!step || step->event != Event::data) {
            state.SkipWithError("parse failed");
            break;
        }
        benchmark::DoNotOptimize(step->payload.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(wire.size()));
}
BENCHMARK(BM_parse_masked_64k);

void BM_parse_text_small(benchmark::State& state) {
    constexpr int kMessages = 1000;
    const std::string text = message_text();
    std::string wire;
    for (int i = 0; i < kMessages; ++i) {
        append_frame(wire, Opcode::text, text);
    }
    Parser parser(Role::client);
    for (auto _ : state) {
        std::span<char> rest(wire);
        int messages = 0;
        while (!rest.empty()) {
            const Result<ParseResult> step = parser.parse(rest);
            if (!step) {
                state.SkipWithError("parse failed");
                return;
            }
            rest = rest.subspan(step->consumed);
            messages += step->last ? 1 : 0;
        }
        benchmark::DoNotOptimize(messages);
    }
    state.SetItemsProcessed(state.iterations() * kMessages);
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(wire.size()));
}
BENCHMARK(BM_parse_text_small);

} // namespace
} // namespace degitx::ws
