#include <degitx/core/result.hpp>

#include <benchmark/benchmark.h>

namespace {

using degitx::Errc;
using degitx::Error;
using degitx::Result;

// Opaque inputs keep the optimizer from folding whole call chains.
DEGITX_NOINLINE Result<int> leaf(int v) {
    if (v < 0) [[unlikely]] {
        return Errc::out_of_range;
    }
    return v + 1;
}

DEGITX_NOINLINE Result<int> middle(int v) {
    DEGITX_TRY_ASSIGN(const int x, leaf(v));
    return x * 2;
}

DEGITX_NOINLINE Result<int> top(int v) {
    DEGITX_TRY_ASSIGN(const int x, middle(v));
    return x - 3;
}

DEGITX_NOINLINE int plain_leaf(int v) {
    return v < 0 ? -1 : v + 1;
}

DEGITX_NOINLINE int plain_middle(int v) {
    const int x = plain_leaf(v);
    return x < 0 ? x : x * 2;
}

DEGITX_NOINLINE int plain_top(int v) {
    const int x = plain_middle(v);
    return x < 0 ? x : x - 3;
}

// Baseline: the same three-level chain with an in-band error value.
void bm_plain_int_chain(benchmark::State& state) {
    int v = 1;
    for (auto _ : state) {
        benchmark::DoNotOptimize(v);
        benchmark::DoNotOptimize(plain_top(v));
    }
}
BENCHMARK(bm_plain_int_chain);

void bm_result_chain_success(benchmark::State& state) {
    int v = 1;
    for (auto _ : state) {
        benchmark::DoNotOptimize(v);
        benchmark::DoNotOptimize(top(v));
    }
}
BENCHMARK(bm_result_chain_success);

void bm_result_chain_error(benchmark::State& state) {
    int v = -1;
    for (auto _ : state) {
        benchmark::DoNotOptimize(v);
        benchmark::DoNotOptimize(top(v));
    }
}
BENCHMARK(bm_result_chain_error);

void bm_error_with_context(benchmark::State& state) {
    for (auto _ : state) {
        Error error = Error{Errc::not_found}.with_context("opening file");
        benchmark::DoNotOptimize(error);
    }
}
BENCHMARK(bm_error_with_context);

void bm_error_copy_with_chain(benchmark::State& state) {
    const Error source = Error{Errc::io_error, "disk"}.with_context("saving");
    for (auto _ : state) {
        Error copy = source;
        benchmark::DoNotOptimize(copy);
    }
}
BENCHMARK(bm_error_copy_with_chain);

void bm_error_message(benchmark::State& state) {
    const Error source = Error{Errc::io_error, "disk"}.with_context("saving");
    for (auto _ : state) {
        benchmark::DoNotOptimize(source.message());
    }
}
BENCHMARK(bm_error_message);

} // namespace
