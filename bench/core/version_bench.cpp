// Plumbing check for the benchmark setup; real core benchmarks arrive in stage 1.

#include <degitx/core/version.hpp>

#include <benchmark/benchmark.h>

namespace {

void bm_library_version_string(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::library_version_string());
    }
}
BENCHMARK(bm_library_version_string);

} // namespace
