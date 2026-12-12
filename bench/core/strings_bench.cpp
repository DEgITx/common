#include <degitx/core/ascii.hpp>
#include <degitx/core/encoding.hpp>
#include <degitx/core/hash.hpp>
#include <degitx/core/parse.hpp>
#include <degitx/core/strings.hpp>
#include <degitx/core/utf8.hpp>

#include <benchmark/benchmark.h>

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>

namespace {

constexpr std::size_t kTextSize = 4096;

void set_bytes(benchmark::State& state, std::size_t size) {
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) *
                            static_cast<std::int64_t>(size));
}

std::string random_bytes(std::size_t size) {
    std::string data(size, '\0');
    std::mt19937_64 rng(42);
    for (char& c : data) {
        c = static_cast<char>(rng());
    }
    return data;
}

std::string ascii_text() {
    std::string text;
    while (text.size() < kTextSize) {
        text += "GET /index.html HTTP/1.1 Host: example.org Accept: */* ";
    }
    text.resize(kTextSize);
    return text;
}

// Mostly two-byte (Cyrillic) and some ASCII and four-byte text, the usual non-English case.
std::string mixed_text() {
    std::string text;
    while (text.size() + 16 < kTextSize) {
        text += "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "; // "Привет "
        text += "ok \xF0\x9F\x98\x80 ";
    }
    return text;
}

// --- UTF-8 -----------------------------------------------------------------------------------

// Baseline: decode code point by code point, without the eight-bytes-at-a-time ASCII path.
bool utf8_valid_naive(std::string_view text) {
    while (!text.empty()) {
        const degitx::Utf8Decoded decoded = degitx::utf8_decode(text);
        if (!decoded.valid) {
            return false;
        }
        text.remove_prefix(decoded.size);
    }
    return true;
}

template <bool Naive>
void bm_utf8_validate(benchmark::State& state, std::string text) {
    for (auto _ : state) {
        std::string_view view = text;
        benchmark::DoNotOptimize(view);
        if constexpr (Naive) {
            benchmark::DoNotOptimize(utf8_valid_naive(view));
        } else {
            benchmark::DoNotOptimize(degitx::utf8_is_valid(view));
        }
    }
    set_bytes(state, text.size());
}
BENCHMARK_CAPTURE(bm_utf8_validate<false>, ascii, ascii_text());
BENCHMARK_CAPTURE(bm_utf8_validate<true>, ascii_naive, ascii_text());
BENCHMARK_CAPTURE(bm_utf8_validate<false>, mixed, mixed_text());
BENCHMARK_CAPTURE(bm_utf8_validate<true>, mixed_naive, mixed_text());

// --- hex / base64 ----------------------------------------------------------------------------

void bm_base64_encode(benchmark::State& state) {
    const std::string data = random_bytes(kTextSize);
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::base64_encode(data));
    }
    set_bytes(state, data.size());
}
BENCHMARK(bm_base64_encode);

void bm_base64_decode(benchmark::State& state) {
    const std::string text = degitx::base64_encode(random_bytes(kTextSize));
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::base64_decode(text));
    }
    set_bytes(state, text.size());
}
BENCHMARK(bm_base64_decode);

void bm_hex_encode(benchmark::State& state) {
    const std::string data = random_bytes(kTextSize);
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::hex_encode(data));
    }
    set_bytes(state, data.size());
}
BENCHMARK(bm_hex_encode);

void bm_hex_decode(benchmark::State& state) {
    const std::string text = degitx::hex_encode(random_bytes(kTextSize));
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::hex_decode(text));
    }
    set_bytes(state, text.size());
}
BENCHMARK(bm_hex_decode);

// --- numbers ---------------------------------------------------------------------------------

void bm_parse_int(benchmark::State& state) {
    for (auto _ : state) {
        std::string_view text = "-1234567890123";
        benchmark::DoNotOptimize(text);
        benchmark::DoNotOptimize(degitx::parse_int<std::int64_t>(text));
    }
}
BENCHMARK(bm_parse_int);

void bm_parse_double(benchmark::State& state) {
    for (auto _ : state) {
        std::string_view text = "-3.14159265358979e-12";
        benchmark::DoNotOptimize(text);
        benchmark::DoNotOptimize(degitx::parse_double(text));
    }
}
BENCHMARK(bm_parse_double);

// Baseline: the locale-dependent std::strtod (the fallback of the reference ii code).
void bm_parse_double_strtod(benchmark::State& state) {
    const std::string text = "-3.14159265358979e-12";
    for (auto _ : state) {
        const char* data = text.c_str();
        benchmark::DoNotOptimize(data);
        benchmark::DoNotOptimize(std::strtod(data, nullptr));
    }
}
BENCHMARK(bm_parse_double_strtod);

// --- ASCII / split ---------------------------------------------------------------------------

void bm_iequals(benchmark::State& state) {
    for (auto _ : state) {
        std::string_view a = "Content-Length";
        std::string_view b = "content-length";
        benchmark::DoNotOptimize(a);
        benchmark::DoNotOptimize(b);
        benchmark::DoNotOptimize(degitx::iequals(a, b));
    }
}
BENCHMARK(bm_iequals);

// Baseline: std::tolower per character (locale-dependent, out-of-line calls).
void bm_iequals_tolower(benchmark::State& state) {
    for (auto _ : state) {
        std::string_view a = "Content-Length";
        std::string_view b = "content-length";
        benchmark::DoNotOptimize(a);
        benchmark::DoNotOptimize(b);
        bool equal = a.size() == b.size();
        for (std::size_t i = 0; equal && i < a.size(); ++i) {
            equal = std::tolower(static_cast<unsigned char>(a[i])) ==
                    std::tolower(static_cast<unsigned char>(b[i]));
        }
        benchmark::DoNotOptimize(equal);
    }
}
BENCHMARK(bm_iequals_tolower);

void bm_hash_case_insensitive(benchmark::State& state) {
    const degitx::AsciiCaseInsensitiveHash hash;
    for (auto _ : state) {
        std::string_view key = "Content-Length";
        benchmark::DoNotOptimize(key);
        benchmark::DoNotOptimize(hash(key));
    }
}
BENCHMARK(bm_hash_case_insensitive);

void bm_hash_case_sensitive(benchmark::State& state) {
    const degitx::TransparentHash hash;
    for (auto _ : state) {
        std::string_view key = "Content-Length";
        benchmark::DoNotOptimize(key);
        benchmark::DoNotOptimize(hash(key));
    }
}
BENCHMARK(bm_hash_case_sensitive);

void bm_split(benchmark::State& state) {
    std::string line;
    for (int i = 0; i < 32; ++i) {
        line += "field" + std::to_string(i) + ",";
    }
    for (auto _ : state) {
        std::size_t total = 0;
        for (const std::string_view field : degitx::split(line, ',')) {
            total += field.size();
        }
        benchmark::DoNotOptimize(total);
    }
    set_bytes(state, line.size());
}
BENCHMARK(bm_split);

} // namespace
