#include <degitx/core/crc.hpp>
#include <degitx/core/hash.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <string_view>

namespace {

std::string random_bytes(std::size_t size) {
    std::string data(size, '\0');
    std::mt19937_64 rng(42);
    for (char& c : data) {
        c = static_cast<char>(rng());
    }
    return data;
}

// FNV-1a: the simple byte-at-a-time baseline (used by the reference dx code).
std::uint64_t fnv1a(std::string_view data) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    for (const char c : data) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

void set_bytes(benchmark::State& state) {
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}

void bm_hash_rapidhash(benchmark::State& state) {
    const std::string data = random_bytes(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        std::string_view view = data;
        benchmark::DoNotOptimize(view);
        benchmark::DoNotOptimize(degitx::hash_bytes(view));
    }
    set_bytes(state);
}

void bm_hash_std(benchmark::State& state) {
    const std::string data = random_bytes(static_cast<std::size_t>(state.range(0)));
    const std::hash<std::string_view> hasher;
    for (auto _ : state) {
        std::string_view view = data;
        benchmark::DoNotOptimize(view);
        benchmark::DoNotOptimize(hasher(view));
    }
    set_bytes(state);
}

void bm_hash_fnv1a(benchmark::State& state) {
    const std::string data = random_bytes(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        std::string_view view = data;
        benchmark::DoNotOptimize(view);
        benchmark::DoNotOptimize(fnv1a(view));
    }
    set_bytes(state);
}

void bm_crc32(benchmark::State& state) {
    const std::string data = random_bytes(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::crc32(data));
    }
    set_bytes(state);
}

void bm_crc32c(benchmark::State& state) {
    const std::string data = random_bytes(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::crc32c(data));
    }
    set_bytes(state);
}

void bm_crc32c_portable(benchmark::State& state) {
    const std::string data = random_bytes(static_cast<std::size_t>(state.range(0)));
    const auto bytes = std::as_bytes(std::span{data.data(), data.size()});
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::detail::crc32c_portable(bytes, 0));
    }
    set_bytes(state);
}

void hash_sizes(benchmark::Benchmark* b) {
    for (const std::int64_t size : {4, 8, 16, 32, 64, 256, 4096, 65536}) {
        b->Arg(size);
    }
}

void crc_sizes(benchmark::Benchmark* b) {
    for (const std::int64_t size : {64, 4096, 1 << 20}) {
        b->Arg(size);
    }
}

BENCHMARK(bm_hash_rapidhash)->Apply(hash_sizes);
BENCHMARK(bm_hash_std)->Apply(hash_sizes);
BENCHMARK(bm_hash_fnv1a)->Apply(hash_sizes);
BENCHMARK(bm_crc32)->Apply(crc_sizes);
BENCHMARK(bm_crc32c)->Apply(crc_sizes);
BENCHMARK(bm_crc32c_portable)->Apply(crc_sizes);

} // namespace
