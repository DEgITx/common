#pragma once

// Fast, deterministic, non-cryptographic pseudo-random numbers (ADR 0003).
//
//   Xoshiro256PlusPlus rng(seed);     // 32 bytes of state, the 64-bit seed is expanded by
//   SplitMix64 rng()                             // next std::uint64_t; a
//   std::uniform_random_bit_generator uniform_below(rng, n)             // integer in [0, n),
//   unbiased uniform_int(rng, low, high)       // integer in [low, high] (inclusive), unbiased
//   uniform_double(rng)               // double in [0, 1) with 53 random bits
//   bernoulli(rng, p)                 // true with probability p
//   shuffle(rng, items)               // uniform random permutation (Fisher-Yates)
//   fill_random(rng, bytes)           // random bytes
//   rng.jump(), rng.long_jump()       // skip 2^128 / 2^192 outputs: non-overlapping streams
//   SplitMix64 mix(seed)              // 8-byte generator for seeding and deriving seeds
//
// Determinism: for a given seed, every generator and every function here produces the same
// values on every platform, compiler and build type. That is not true of std::mt19937 with the
// std distributions, whose algorithms are implementation-specific. The sequences are part of the
// API: changing them is a breaking change noted in CHANGELOG.
//
// Not cryptographically secure: the state can be reconstructed from a few outputs. Never use
// these generators for keys, tokens, nonces or identifiers that an attacker must not predict
// (sys::secure_random is the source for those, and for unpredictable seeds).
//
// A generator is a plain value: not thread-safe, cheap to copy (a copy repeats the sequence).
// Give each thread its own generator: copies of one seeded generator advanced by different
// numbers of jump() calls produce non-overlapping streams.

#include <degitx/core/assert.hpp>
#include <degitx/core/detail/int128.hpp>
#include <degitx/core/endian.hpp>

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <ranges>
#include <span>
#include <type_traits>

namespace degitx {

// A uniform random bit generator (std::uniform_random_bit_generator, spelled out here to keep
// <random> out of this header) that returns all 64 bits of each value: the functions below rely
// on every bit being random. Satisfied by our generators and by std::mt19937_64.
template <class G>
concept RandomGenerator64 =
    std::invocable<G&> && std::same_as<std::invoke_result_t<G&>, std::uint64_t> && requires {
        { (G::min)() } -> std::same_as<std::uint64_t>;
        { (G::max)() } -> std::same_as<std::uint64_t>;
        requires std::bool_constant<((G::min)() == 0)>::value;
        requires std::bool_constant<((G::max)() ==
                                     (std::numeric_limits<std::uint64_t>::max)())>::value;
    };

// --- Generators ------------------------------------------------------------------------------

// SplitMix64 (Steele, Lea, Flood; public-domain reference by Sebastiano Vigna): a Weyl sequence
// passed through a bijective mixer. Period 2^64, every seed is valid. Used to expand one 64-bit
// seed into a larger state, and to derive independent seeds from one master seed.
class SplitMix64 {
public:
    using result_type = std::uint64_t;

    constexpr explicit SplitMix64(std::uint64_t seed) noexcept : state_(seed) {}

    [[nodiscard]] static constexpr result_type(min)() noexcept { return 0; }
    [[nodiscard]] static constexpr result_type(max)() noexcept {
        return (std::numeric_limits<result_type>::max)();
    }

    constexpr result_type operator()() noexcept {
        state_ += 0x9e3779b97f4a7c15ULL;
        std::uint64_t z = state_;
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }

    [[nodiscard]] constexpr std::uint64_t state() const noexcept { return state_; }

    friend constexpr bool operator==(const SplitMix64&, const SplitMix64&) noexcept = default;

private:
    std::uint64_t state_;
};

// xoshiro256++ 1.0 (David Blackman, Sebastiano Vigna; public-domain reference code): the
// general-purpose generator of this library. 256-bit state, period 2^256 - 1, passes BigCrush
// and PractRand; about 1 ns per value. Outputs are bit-identical to the reference.
class Xoshiro256PlusPlus {
public:
    using result_type = std::uint64_t;
    using State = std::array<std::uint64_t, 4>;

    // Expands `seed` with SplitMix64, as the authors recommend: any seed, including 0, gives a
    // well-mixed, valid state.
    constexpr explicit Xoshiro256PlusPlus(std::uint64_t seed) noexcept {
        SplitMix64 mixer(seed);
        for (std::uint64_t& word : state_) {
            word = mixer();
        }
    }

    // Restores a state saved with state(). The all-zero state is invalid (the generator would
    // only produce zeros) and is a checked precondition.
    constexpr explicit Xoshiro256PlusPlus(const State& state) noexcept : state_(state) {
        DEGITX_CHECK_MSG((state[0] | state[1] | state[2] | state[3]) != 0,
                         "xoshiro256++ state must not be all zero");
    }

    [[nodiscard]] static constexpr result_type(min)() noexcept { return 0; }
    [[nodiscard]] static constexpr result_type(max)() noexcept {
        return (std::numeric_limits<result_type>::max)();
    }

    constexpr result_type operator()() noexcept {
        const std::uint64_t result = std::rotl(state_[0] + state_[3], 23) + state_[0];
        step();
        return result;
    }

    // Equivalent to 2^128 calls of operator(). Gives up to 2^128 non-overlapping streams of
    // 2^128 values each, e.g. one per thread.
    constexpr void jump() noexcept {
        apply_polynomial({0x180ec6d33cfd0abaULL, 0xd5a61266f0c9392cULL, 0xa9582618e03fc9aaULL,
                          0x39abdc4529b1661cULL});
    }

    // Equivalent to 2^192 calls of operator(): 2^64 starting points, each of which can be split
    // further with jump(), for a two-level hierarchy (machines, then threads).
    constexpr void long_jump() noexcept {
        apply_polynomial({0x76e15d3efefdcbbfULL, 0xc5004e441c522fb3ULL, 0x77710069854ee241ULL,
                          0x39109bb02acbe635ULL});
    }

    [[nodiscard]] constexpr const State& state() const noexcept { return state_; }

    friend constexpr bool operator==(const Xoshiro256PlusPlus&,
                                     const Xoshiro256PlusPlus&) noexcept = default;

private:
    // The linear engine shared by the xoshiro256 family.
    constexpr void step() noexcept {
        const std::uint64_t t = state_[1] << 17U;
        state_[2] ^= state_[0];
        state_[3] ^= state_[1];
        state_[1] ^= state_[2];
        state_[0] ^= state_[3];
        state_[2] ^= t;
        state_[3] = std::rotl(state_[3], 45);
    }

    // Replaces the state with p(T) applied to it, where T is one step and p the polynomial
    // whose coefficients are the bits of `polynomial`; the jump polynomials are x^(2^128) and
    // x^(2^192) modulo the characteristic polynomial of T.
    constexpr void apply_polynomial(const State& polynomial) noexcept {
        State result{};
        for (const std::uint64_t word : polynomial) {
            for (unsigned bit = 0; bit < 64; ++bit) {
                if (((word >> bit) & 1U) != 0) {
                    for (std::size_t i = 0; i < result.size(); ++i) {
                        result[i] ^= state_[i];
                    }
                }
                step();
            }
        }
        state_ = result;
    }

    State state_{};
};

// --- Distributions ---------------------------------------------------------------------------
// They work with any RandomGenerator64 and consume a documented, platform-independent number of
// values, so a seeded generator reproduces the same results everywhere.

// A uniformly distributed integer in [0, bound). Unbiased: Lemire's multiply-shift method with
// rejection, which needs a division only in the rare case where a rejection is possible.
// bound == 0 is a precondition violation (checked in debug builds; returns 0 in release).
template <RandomGenerator64 G>
[[nodiscard]] constexpr std::uint64_t uniform_below(G& rng,
                                                    std::uint64_t bound) noexcept(noexcept(rng())) {
    DEGITX_ASSERT_MSG(bound != 0, "uniform_below: empty range");
    detail::WideProduct product = detail::multiply_wide(rng(), bound);
    if (product.low < bound) {
        // 2^64 mod bound: products whose low half falls below it would over-represent the
        // first values of the range.
        const std::uint64_t threshold = (0 - bound) % bound;
        while (product.low < threshold) {
            product = detail::multiply_wide(rng(), bound);
        }
    }
    return product.high;
}

template <class T>
concept RandomInteger = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool>;

// A uniformly distributed integer in [low, high], both inclusive, so that the full range of
// the type is expressible. low > high is a precondition violation (checked in debug builds).
template <RandomInteger T, RandomGenerator64 G>
[[nodiscard]] constexpr T uniform_int(G& rng, T low, T high) noexcept(noexcept(rng())) {
    DEGITX_ASSERT_MSG(low <= high, "uniform_int: low > high");
    using Unsigned = std::make_unsigned_t<T>;
    // Modulo 2^N arithmetic in the unsigned type gives the distance for signed types too.
    const auto distance = static_cast<std::uint64_t>(
        static_cast<Unsigned>(static_cast<Unsigned>(high) - static_cast<Unsigned>(low)));
    if (distance == (std::numeric_limits<std::uint64_t>::max)()) {
        return static_cast<T>(rng()); // the whole 64-bit range
    }
    const std::uint64_t offset = uniform_below(rng, distance + 1);
    return static_cast<T>(static_cast<Unsigned>(static_cast<Unsigned>(low) + offset));
}

// A uniformly distributed double in [0, 1): the top 53 bits of one value, scaled. Every
// result is a multiple of 2^-53; 1.0 is never returned.
template <RandomGenerator64 G>
[[nodiscard]] constexpr double uniform_double(G& rng) noexcept(noexcept(rng())) {
    // Through int64_t: the value fits in 53 bits, and a signed conversion is one instruction on
    // x64, where uint64_t -> double needs a fix-up sequence without AVX-512.
    return static_cast<double>(static_cast<std::int64_t>(rng() >> 11U)) * 0x1.0p-53;
}

// true with probability `probability`: never for p <= 0, always for p >= 1. Consumes one value.
template <RandomGenerator64 G>
[[nodiscard]] constexpr bool bernoulli(G& rng, double probability) noexcept(noexcept(rng())) {
    return uniform_double(rng) < probability;
}

// Permutes `items` uniformly at random (Fisher-Yates, from the back). Unlike std::shuffle, the
// result for a given generator state is the same with every standard library.
template <RandomGenerator64 G, std::ranges::random_access_range Range>
    requires std::ranges::sized_range<Range> && std::permutable<std::ranges::iterator_t<Range>>
// A forwarding reference to accept temporary views (a span, a subrange); only iterated.
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward)
constexpr void shuffle(G& rng, Range&& items) {
    const auto first = std::ranges::begin(items);
    using Difference = std::ranges::range_difference_t<Range>;
    for (auto remaining = static_cast<std::uint64_t>(std::ranges::size(items)); remaining > 1;
         --remaining) {
        const std::uint64_t chosen = uniform_below(rng, remaining);
        std::ranges::iter_swap(first + static_cast<Difference>(remaining - 1),
                               first + static_cast<Difference>(chosen));
    }
}

// Fills `out` with random bytes: each value supplies 8 bytes, little-endian; a partial tail
// takes the low bytes of one more value.
template <RandomGenerator64 G>
void fill_random(G& rng, std::span<std::byte> out) noexcept(noexcept(rng())) {
    std::byte* p = out.data();
    std::size_t remaining = out.size();
    for (; remaining >= 8; remaining -= 8, p += 8) {
        write_le(p, rng());
    }
    if (remaining != 0) {
        std::uint64_t value = rng();
        for (; remaining != 0; --remaining, ++p, value >>= 8U) {
            *p = static_cast<std::byte>(value & 0xFFU);
        }
    }
}

template <RandomGenerator64 G>
void fill_random(G& rng, std::span<unsigned char> out) noexcept(noexcept(rng())) {
    fill_random(rng, std::as_writable_bytes(out));
}

} // namespace degitx
