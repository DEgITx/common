#include <degitx/core/time.hpp>

#include <benchmark/benchmark.h>

#include <chrono>
#include <string>
#include <string_view>

namespace {

const degitx::UtcTime kTime{std::chrono::microseconds{1'709'211'909'250'000}}; // 2024-02-29

void bm_format_rfc3339(benchmark::State& state) {
    std::string out;
    for (auto _ : state) {
        out.clear();
        degitx::append_rfc3339(out, kTime);
        benchmark::DoNotOptimize(out.data());
    }
}
BENCHMARK(bm_format_rfc3339);

void bm_to_date_time(benchmark::State& state) {
    degitx::UtcTime time = kTime;
    for (auto _ : state) {
        benchmark::DoNotOptimize(time);
        benchmark::DoNotOptimize(degitx::to_date_time(time));
    }
}
BENCHMARK(bm_to_date_time);

template <auto Parse>
void bm_parse(benchmark::State& state, std::string_view text) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(text);
        benchmark::DoNotOptimize(Parse(text));
    }
}
BENCHMARK_CAPTURE(bm_parse<degitx::parse_rfc3339>, rfc3339, "2024-02-29T13:05:09.250+03:00");
BENCHMARK_CAPTURE(bm_parse<degitx::parse_http_date>, http, "Thu, 29 Feb 2024 13:05:09 GMT");
BENCHMARK_CAPTURE(bm_parse<degitx::parse_rss_date>, rss, "Thu, 29 Feb 2024 13:05:09 +0300");

} // namespace
