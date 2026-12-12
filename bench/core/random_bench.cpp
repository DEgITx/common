#include <degitx/core/detail/int128.hpp>
#include <degitx/core/random.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <random>
#include <vector>

namespace {

// --- Candidates considered in ADR 0003 (benchmark-only implementations) ----------------------

class Xoshiro256StarStar {
public:
    using result_type = std::uint64_t;
    explicit Xoshiro256StarStar(std::uint64_t seed) {
        degitx::SplitMix64 mixer(seed);
        for (std::uint64_t& word : s_) {
            word = mixer();
        }
    }
    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }
    result_type operator()() {
        const std::uint64_t result = std::rotl(s_[1] * 5, 7) * 9;
        const std::uint64_t t = s_[1] << 17U;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = std::rotl(s_[3], 45);
        return result;
    }

private:
    std::array<std::uint64_t, 4> s_{};
};

// PCG32 (XSH-RR, 64-bit state, as in the reference dx code): two calls per 64-bit value.
class Pcg32 {
public:
    using result_type = std::uint64_t;
    explicit Pcg32(std::uint64_t seed) : state_(seed + kIncrement) { next32(); }
    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }
    result_type operator()() { return (std::uint64_t{next32()} << 32U) | next32(); }

private:
    static constexpr std::uint64_t kIncrement = 0xda3e39cb94b95bdbULL;
    std::uint32_t next32() {
        const std::uint64_t previous = state_;
        state_ = previous * 6364136223846793005ULL + kIncrement;
        const auto xorshifted = static_cast<std::uint32_t>(((previous >> 18U) ^ previous) >> 27U);
        const auto rotation = static_cast<int>(previous >> 59U);
        return std::rotr(xorshifted, rotation);
    }
    std::uint64_t state_;
};

// PCG64 DXSM (NumPy's default since 1.21): 128-bit LCG, cheap multiplier, DXSM output.
class Pcg64Dxsm {
public:
    using result_type = std::uint64_t;
    explicit Pcg64Dxsm(std::uint64_t seed) : low_(seed), high_(~seed) {}
    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }
    result_type operator()() {
        std::uint64_t hi = high_;
        const std::uint64_t lo = low_ | 1U;
        hi ^= hi >> 32U;
        hi *= kMultiplier;
        hi ^= hi >> 48U;
        hi *= lo;
        const degitx::detail::WideProduct product =
            degitx::detail::multiply_wide(low_, kMultiplier);
        const std::uint64_t new_low = product.low + kIncrementLow;
        high_ =
            high_ * kMultiplier + product.high + kIncrementHigh + (new_low < product.low ? 1U : 0U);
        low_ = new_low;
        return hi;
    }

private:
    static constexpr std::uint64_t kMultiplier = 0xda942042e4dd58b5ULL;
    static constexpr std::uint64_t kIncrementLow = 0x5851f42d4c957f2dULL;
    static constexpr std::uint64_t kIncrementHigh = 0x14057b7ef767814fULL;
    std::uint64_t low_;
    std::uint64_t high_;
};

// wyrand (Wang Yi): 64-bit state, one 128-bit multiply per value; period 2^64.
class WyRand {
public:
    using result_type = std::uint64_t;
    explicit WyRand(std::uint64_t seed) : state_(seed) {}
    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }
    result_type operator()() {
        state_ += 0xa0761d6478bd642fULL;
        const degitx::detail::WideProduct product =
            degitx::detail::multiply_wide(state_, state_ ^ 0xe7037ed1a0b428dbULL);
        return product.low ^ product.high;
    }

private:
    std::uint64_t state_;
};

// --- Raw generator throughput ----------------------------------------------------------------

template <class Generator>
void bm_generate(benchmark::State& state) {
    Generator rng(42);
    for (auto _ : state) {
        benchmark::DoNotOptimize(rng());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 8);
}
BENCHMARK_TEMPLATE(bm_generate, degitx::Xoshiro256PlusPlus);
BENCHMARK_TEMPLATE(bm_generate, Xoshiro256StarStar);
BENCHMARK_TEMPLATE(bm_generate, degitx::SplitMix64);
BENCHMARK_TEMPLATE(bm_generate, WyRand);
BENCHMARK_TEMPLATE(bm_generate, Pcg32);
BENCHMARK_TEMPLATE(bm_generate, Pcg64Dxsm);
BENCHMARK_TEMPLATE(bm_generate, std::mt19937_64);

// Sum of a batch: measures throughput when values feed dependent arithmetic, as in a
// simulation loop, rather than the latency of one call.
template <class Generator>
void bm_generate_batch(benchmark::State& state) {
    Generator rng(42);
    for (auto _ : state) {
        std::uint64_t sum = 0;
        for (int i = 0; i < 1024; ++i) {
            sum += rng();
        }
        benchmark::DoNotOptimize(sum);
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * 1024);
}
BENCHMARK_TEMPLATE(bm_generate_batch, degitx::Xoshiro256PlusPlus);
BENCHMARK_TEMPLATE(bm_generate_batch, Xoshiro256StarStar);
BENCHMARK_TEMPLATE(bm_generate_batch, degitx::SplitMix64);
BENCHMARK_TEMPLATE(bm_generate_batch, WyRand);
BENCHMARK_TEMPLATE(bm_generate_batch, Pcg32);
BENCHMARK_TEMPLATE(bm_generate_batch, Pcg64Dxsm);
BENCHMARK_TEMPLATE(bm_generate_batch, std::mt19937_64);

// --- Distributions vs. the standard library --------------------------------------------------

void bm_uniform_below(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(42);
    const auto bound = static_cast<std::uint64_t>(state.range(0));
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::uniform_below(rng, bound));
    }
}
BENCHMARK(bm_uniform_below)->Arg(6)->Arg(1000003);

void bm_std_uniform_int_mt19937_64(benchmark::State& state) {
    std::mt19937_64 rng(42);
    std::uniform_int_distribution<std::uint64_t> distribution(
        0, static_cast<std::uint64_t>(state.range(0)) - 1);
    for (auto _ : state) {
        benchmark::DoNotOptimize(distribution(rng));
    }
}
BENCHMARK(bm_std_uniform_int_mt19937_64)->Arg(6)->Arg(1000003);

void bm_std_uniform_int_xoshiro(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(42);
    std::uniform_int_distribution<std::uint64_t> distribution(
        0, static_cast<std::uint64_t>(state.range(0)) - 1);
    for (auto _ : state) {
        benchmark::DoNotOptimize(distribution(rng));
    }
}
BENCHMARK(bm_std_uniform_int_xoshiro)->Arg(6)->Arg(1000003);

void bm_uniform_double(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(42);
    for (auto _ : state) {
        benchmark::DoNotOptimize(degitx::uniform_double(rng));
    }
}
BENCHMARK(bm_uniform_double);

void bm_std_uniform_real_mt19937_64(benchmark::State& state) {
    std::mt19937_64 rng(42);
    std::uniform_real_distribution<double> distribution(0.0, 1.0);
    for (auto _ : state) {
        benchmark::DoNotOptimize(distribution(rng));
    }
}
BENCHMARK(bm_std_uniform_real_mt19937_64);

std::vector<int> iota_vector(std::size_t size) {
    std::vector<int> items(size);
    std::iota(items.begin(), items.end(), 0);
    return items;
}

void bm_shuffle(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(42);
    std::vector<int> items = iota_vector(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        degitx::shuffle(rng, items);
        benchmark::DoNotOptimize(items.data());
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(bm_shuffle)->Arg(1024);

void bm_std_shuffle_mt19937_64(benchmark::State& state) {
    std::mt19937_64 rng(42);
    std::vector<int> items = iota_vector(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        std::shuffle(items.begin(), items.end(), rng);
        benchmark::DoNotOptimize(items.data());
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(bm_std_shuffle_mt19937_64)->Arg(1024);

void bm_fill_random(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(42);
    std::vector<std::byte> bytes(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        degitx::fill_random(rng, bytes);
        benchmark::DoNotOptimize(bytes.data());
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(bm_fill_random)->Arg(20)->Arg(4096);

void bm_jump(benchmark::State& state) {
    degitx::Xoshiro256PlusPlus rng(42);
    for (auto _ : state) {
        rng.jump();
        benchmark::DoNotOptimize(rng);
    }
}
BENCHMARK(bm_jump);

} // namespace
