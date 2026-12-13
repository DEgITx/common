// Metric update costs, alone and with N threads updating the same metric (the contended case
// shares one cache line), the series lookup with labels, and exposition of a registry.

#include <degitx/metrics/metrics.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace degitx::metrics {
namespace {

Counter g_counter;
Gauge g_gauge;
Histogram g_histogram; // kDefaultBuckets: 11 bounds

void BM_counter_inc(benchmark::State& state) {
    for (auto _ : state) {
        g_counter.inc();
    }
    benchmark::DoNotOptimize(g_counter.value());
}
BENCHMARK(BM_counter_inc)->ThreadRange(1, 8)->UseRealTime();

void BM_gauge_add(benchmark::State& state) {
    for (auto _ : state) {
        g_gauge.add(1.0);
    }
    benchmark::DoNotOptimize(g_gauge.value());
}
BENCHMARK(BM_gauge_add)->ThreadRange(1, 8)->UseRealTime();

void BM_histogram_observe(benchmark::State& state) {
    // Latencies spread over the buckets, so the bucket search is not always predicted.
    constexpr std::array<double, 8> kValues{0.003, 0.02, 0.0007, 0.3, 0.06, 1.7, 0.011, 12.0};
    std::size_t i = static_cast<std::size_t>(state.thread_index());
    for (auto _ : state) {
        g_histogram.observe(kValues[i++ % kValues.size()]);
    }
}
BENCHMARK(BM_histogram_observe)->ThreadRange(1, 8)->UseRealTime();

void BM_family_with(benchmark::State& state) {
    Registry registry;
    Family<Counter>& family = registry.counter_family("responses_total", "", {"method", "code"});
    constexpr std::array<std::string_view, 4> kCodes{"200", "301", "404", "500"};
    for (const std::string_view code : kCodes) {
        family.with({"GET", code}).inc();
        family.with({"POST", code}).inc();
    }
    std::size_t i = 0;
    for (auto _ : state) {
        family.with({"POST", kCodes[i++ % kCodes.size()]}).inc();
    }
}
BENCHMARK(BM_family_with);

void BM_write_prometheus(benchmark::State& state) {
    Registry registry;
    Family<Counter>& counters = registry.counter_family("requests_total", "Requests.", {"id"});
    Family<Histogram>& histograms =
        registry.histogram_family("latency_seconds", "Latency.", {"id"});
    const auto series = static_cast<std::size_t>(state.range(0));
    for (std::size_t i = 0; i < series; ++i) {
        const std::string id = std::to_string(i);
        counters.with({id}).inc(i * 1000);
        histograms.with({id}).observe(static_cast<double>(i) * 0.001);
    }
    std::string out;
    for (auto _ : state) {
        out.clear();
        write_prometheus(out, registry);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(out.size()));
}
BENCHMARK(BM_write_prometheus)->Arg(10)->Arg(1000);

void BM_write_json(benchmark::State& state) {
    Registry registry;
    Family<Counter>& counters = registry.counter_family("requests_total", "Requests.", {"id"});
    Family<Histogram>& histograms =
        registry.histogram_family("latency_seconds", "Latency.", {"id"});
    for (std::size_t i = 0; i < 1000; ++i) {
        const std::string id = std::to_string(i);
        counters.with({id}).inc(i * 1000);
        histograms.with({id}).observe(static_cast<double>(i) * 0.001);
    }
    std::string out;
    for (auto _ : state) {
        out.clear();
        write_json(out, registry);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(out.size()));
}
BENCHMARK(BM_write_json);

} // namespace
} // namespace degitx::metrics
