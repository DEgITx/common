#include <degitx/core/random.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace degitx {
namespace {

using State = Xoshiro256PlusPlus::State;

static_assert(RandomGenerator64<SplitMix64>);
static_assert(RandomGenerator64<Xoshiro256PlusPlus>);
static_assert(RandomGenerator64<std::mt19937_64>);
static_assert(!RandomGenerator64<std::mt19937>); // 32-bit output
static_assert(sizeof(Xoshiro256PlusPlus) == 32);

// Returns scripted values, to drive the rejection paths of the distributions exactly.
class ScriptedGenerator {
public:
    using result_type = std::uint64_t;

    explicit ScriptedGenerator(std::vector<std::uint64_t> values) : values_(std::move(values)) {}

    static constexpr result_type min() { return 0; }
    static constexpr result_type max() { return std::numeric_limits<result_type>::max(); }

    result_type operator()() {
        EXPECT_LT(next_, values_.size()) << "the scripted values ran out";
        return next_ < values_.size() ? values_[next_++] : 0;
    }

    [[nodiscard]] std::size_t consumed() const { return next_; }

private:
    std::vector<std::uint64_t> values_;
    std::size_t next_ = 0;
};
static_assert(RandomGenerator64<ScriptedGenerator>);

// --- Known answers ---------------------------------------------------------------------------
// Expected values were computed independently in Python from the reference algorithms. The
// xoshiro256++ outputs for state {1, 2, 3, 4} match the test vectors of Rust's rand_xoshiro;
// the jump results were checked against T^(2^128) and T^(2^192) computed as GF(2) matrices.

TEST(SplitMix64Test, ReferenceOutputs) {
    SplitMix64 rng(0);
    EXPECT_EQ(rng(), 0xe220a8397b1dcdafULL);
    EXPECT_EQ(rng(), 0x6e789e6aa1b965f4ULL);
    EXPECT_EQ(rng(), 0x06c45d188009454fULL);
    EXPECT_EQ(rng.state(), 3 * 0x9e3779b97f4a7c15ULL);
}

TEST(Xoshiro256PlusPlusTest, ReferenceOutputs) {
    Xoshiro256PlusPlus rng(State{1, 2, 3, 4});
    constexpr std::array<std::uint64_t, 10> kExpected = {
        41943041ULL,
        58720359ULL,
        3588806011781223ULL,
        3591011842654386ULL,
        9228616714210784205ULL,
        9973669472204895162ULL,
        14011001112246962877ULL,
        12406186145184390807ULL,
        15849039046786891736ULL,
        10450023813501588000ULL,
    };
    for (const std::uint64_t expected : kExpected) {
        EXPECT_EQ(rng(), expected);
    }
}

TEST(Xoshiro256PlusPlusTest, SeedIsExpandedWithSplitMix64) {
    const Xoshiro256PlusPlus rng(0);
    EXPECT_EQ(rng.state(), (State{0xe220a8397b1dcdafULL, 0x6e789e6aa1b965f4ULL,
                                  0x06c45d188009454fULL, 0xf88bb8a8724c81ecULL}));

    Xoshiro256PlusPlus seeded(42);
    EXPECT_EQ(seeded(), 0xd0764d4f4476689fULL);
    EXPECT_EQ(seeded(), 0x519e4174576f3791ULL);
    EXPECT_EQ(seeded(), 0xfbe07cfb0c24ed8cULL);
}

TEST(Xoshiro256PlusPlusTest, Jumps) {
    Xoshiro256PlusPlus rng(State{1, 2, 3, 4});
    rng.jump();
    EXPECT_EQ(rng.state(), (State{0x8c7a153956b5f3d1ULL, 0x701f1a713401d85eULL,
                                  0x6527f66a65469085ULL, 0x8386b786c4408050ULL}));

    Xoshiro256PlusPlus far(State{1, 2, 3, 4});
    far.long_jump();
    EXPECT_EQ(far.state(), (State{0x096a8eb71295a400ULL, 0xdbf84991e50f4516ULL,
                                  0x534ee745810d2a0eULL, 0x31655ca1a2215bf1ULL}));
}

TEST(Xoshiro256PlusPlusTest, JumpCommutesWithStepping) {
    // Both are polynomials in the same linear map, so the order must not matter.
    Xoshiro256PlusPlus a(7);
    Xoshiro256PlusPlus b(7);
    static_cast<void>(a());
    a.jump();
    b.jump();
    static_cast<void>(b());
    EXPECT_EQ(a, b);
}

constexpr std::uint64_t first_output(Xoshiro256PlusPlus rng) {
    return rng();
}
static_assert(first_output(Xoshiro256PlusPlus(State{1, 2, 3, 4})) == 41943041ULL);
static_assert(first_output(Xoshiro256PlusPlus(0)) == Xoshiro256PlusPlus(0)());

constexpr State jumped_state() {
    Xoshiro256PlusPlus rng(State{1, 2, 3, 4});
    rng.jump();
    return rng.state();
}
static_assert(jumped_state()[0] == 0x8c7a153956b5f3d1ULL);

// --- Generator behaviour ---------------------------------------------------------------------

TEST(Xoshiro256PlusPlusTest, StateRoundTripAndCopiesRepeatTheSequence) {
    Xoshiro256PlusPlus rng(123);
    static_cast<void>(rng());
    Xoshiro256PlusPlus restored(rng.state());
    Xoshiro256PlusPlus copy = rng;
    EXPECT_EQ(restored, rng);
    for (int i = 0; i < 100; ++i) {
        const std::uint64_t value = rng();
        EXPECT_EQ(restored(), value);
        EXPECT_EQ(copy(), value);
    }
}

TEST(Xoshiro256PlusPlusTest, DifferentSeedsAndJumpedStreamsDiffer) {
    std::set<std::uint64_t> firsts;
    for (std::uint64_t seed = 0; seed < 1000; ++seed) {
        firsts.insert(Xoshiro256PlusPlus(seed)());
    }
    EXPECT_EQ(firsts.size(), 1000U);

    Xoshiro256PlusPlus base(5);
    Xoshiro256PlusPlus stream = base;
    stream.jump();
    EXPECT_NE(stream, base);
    EXPECT_NE(stream(), base());
}

TEST(Xoshiro256PlusPlusTest, WorksWithStandardAlgorithms) {
    Xoshiro256PlusPlus rng(1);
    std::uniform_int_distribution<int> dice(1, 6);
    for (int i = 0; i < 100; ++i) {
        const int value = dice(rng);
        EXPECT_GE(value, 1);
        EXPECT_LE(value, 6);
    }
}

TEST(Xoshiro256PlusPlusTest, BitsAreBalanced) {
    // Each of the 64 output bits is set in about half of the values (6 sigma bounds).
    Xoshiro256PlusPlus rng(2024);
    constexpr int kSamples = 1 << 16;
    std::array<int, 64> ones{};
    for (int i = 0; i < kSamples; ++i) {
        const std::uint64_t value = rng();
        for (unsigned bit = 0; bit < 64; ++bit) {
            ones[bit] += static_cast<int>((value >> bit) & 1U);
        }
    }
    for (const int count : ones) {
        EXPECT_NEAR(count, kSamples / 2, 6 * 128);
    }
}

TEST(Xoshiro256PlusPlusDeathTest, AllZeroStateIsRejected) {
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(Xoshiro256PlusPlus(State{})),
                              "must not be all zero");
}

// --- uniform_below / uniform_int ---------------------------------------------------------------

TEST(UniformBelowTest, KnownAnswers) {
    Xoshiro256PlusPlus rng(42);
    const std::array<std::uint64_t, 10> expected = {4, 1, 5, 4, 4, 3, 0, 3, 1, 5};
    for (const std::uint64_t value : expected) {
        EXPECT_EQ(uniform_below(rng, 6), value);
    }
}

TEST(UniformBelowTest, RejectsTheBiasedProducts) {
    // bound 3: 2^64 mod 3 == 1, so only x == 0 (product low half 0) is rejected.
    ScriptedGenerator rng({0, 0, std::numeric_limits<std::uint64_t>::max()});
    EXPECT_EQ(uniform_below(rng, 3), 2U);
    EXPECT_EQ(rng.consumed(), 3U);
    ScriptedGenerator unbiased({1});
    EXPECT_EQ(uniform_below(unbiased, 3), 0U); // low half 3: no rejection check needed

    // bound 2^63 + 1: 2^64 mod bound == 2^63 - 1, so almost half of all values are rejected.
    // x = 1: product == bound, low half 2^63 + 1, not below the bound: accepted, result 0.
    // x = 2: product == 2^64 + 2, low half 2 < 2^63 - 1: rejected.
    // x = 2^63: product == 2^126 + 2^63, low half 2^63: accepted, result 2^62.
    constexpr std::uint64_t kBound = (std::uint64_t{1} << 63U) + 1;
    ScriptedGenerator large({1, 2, std::uint64_t{1} << 63U});
    EXPECT_EQ(uniform_below(large, kBound), 0U);
    EXPECT_EQ(large.consumed(), 1U);
    EXPECT_EQ(uniform_below(large, kBound), std::uint64_t{1} << 62U);
    EXPECT_EQ(large.consumed(), 3U);
}

TEST(UniformBelowTest, StaysInRangeAndCoversIt) {
    Xoshiro256PlusPlus rng(9);
    EXPECT_EQ(uniform_below(rng, 1), 0U);
    const std::array<std::uint64_t, 6> bounds = {
        2, 3, 7, 1000, (std::uint64_t{1} << 63U) + 1, std::numeric_limits<std::uint64_t>::max()};
    for (const std::uint64_t bound : bounds) {
        for (int i = 0; i < 1000; ++i) {
            EXPECT_LT(uniform_below(rng, bound), bound);
        }
    }
    std::array<int, 7> seen{};
    for (int i = 0; i < 700; ++i) {
        ++seen[static_cast<std::size_t>(uniform_below(rng, 7))];
    }
    for (const int count : seen) {
        EXPECT_GT(count, 0);
    }
}

TEST(UniformBelowTest, IsUniform) {
    // Chi-square over 10 buckets, 9 degrees of freedom: 27.9 is the 0.1% critical value.
    Xoshiro256PlusPlus rng(77);
    constexpr int kSamples = 100000;
    std::array<int, 10> counts{};
    for (int i = 0; i < kSamples; ++i) {
        ++counts[static_cast<std::size_t>(uniform_below(rng, counts.size()))];
    }
    double chi_square = 0;
    constexpr double kExpected = kSamples / 10.0;
    for (const int count : counts) {
        chi_square += (count - kExpected) * (count - kExpected) / kExpected;
    }
    EXPECT_LT(chi_square, 27.9);
}

TEST(UniformIntTest, KnownAnswers) {
    Xoshiro256PlusPlus rng(42);
    const std::array<int, 10> expected = {3, -2, 5, 2, 3, 1, -4, 1, -3, 5};
    for (const int value : expected) {
        EXPECT_EQ(uniform_int(rng, -5, 5), value);
    }
}

TEST(UniformIntTest, Limits) {
    Xoshiro256PlusPlus rng(3);
    EXPECT_EQ(uniform_int(rng, 17, 17), 17);
    EXPECT_EQ(uniform_int(rng, -3, -3), -3);

    // Full 8-bit ranges: every value appears.
    std::set<std::int8_t> signed_values;
    std::set<std::uint8_t> unsigned_values;
    for (int i = 0; i < 20000; ++i) {
        signed_values.insert(uniform_int<std::int8_t>(rng, -128, 127));
        unsigned_values.insert(uniform_int<std::uint8_t>(rng, 0, 255));
    }
    EXPECT_EQ(signed_values.size(), 256U);
    EXPECT_EQ(unsigned_values.size(), 256U);

    // Full 64-bit ranges return the raw value.
    Xoshiro256PlusPlus copy = rng;
    const std::uint64_t raw = copy();
    EXPECT_EQ(uniform_int(rng, std::numeric_limits<std::int64_t>::min(),
                          std::numeric_limits<std::int64_t>::max()),
              static_cast<std::int64_t>(raw));
    EXPECT_EQ(uniform_int(rng, std::uint64_t{0}, std::numeric_limits<std::uint64_t>::max()),
              copy());

    // Ranges near the ends of the type do not overflow.
    for (int i = 0; i < 1000; ++i) {
        const auto low = uniform_int(rng, std::numeric_limits<std::int64_t>::min(),
                                     std::numeric_limits<std::int64_t>::min() + 2);
        EXPECT_LE(low, std::numeric_limits<std::int64_t>::min() + 2);
        const auto high = uniform_int<std::uint32_t>(rng, 4294967290U, 4294967295U);
        EXPECT_GE(high, 4294967290U);
    }
}

constexpr int constexpr_dice() {
    Xoshiro256PlusPlus rng(42);
    return uniform_int(rng, -5, 5);
}
static_assert(constexpr_dice() == 3);

#if DEGITX_ASSERTS_ENABLED
TEST(UniformIntDeathTest, EmptyRangesAreRejected) {
    Xoshiro256PlusPlus rng(1);
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(uniform_below(rng, 0)), "empty range");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(uniform_int(rng, 2, 1)), "low > high");
}
#endif

// --- uniform_double / bernoulli ----------------------------------------------------------------

TEST(UniformDoubleTest, KnownAnswersAndBounds) {
    Xoshiro256PlusPlus rng(42);
    EXPECT_EQ(uniform_double(rng), static_cast<double>(0x1a0ec9a9e88ecdULL) * 0x1.0p-53);
    EXPECT_EQ(uniform_double(rng), static_cast<double>(0x0a33c82e8aede6ULL) * 0x1.0p-53);
    EXPECT_EQ(uniform_double(rng), static_cast<double>(0x1f7c0f9f61849dULL) * 0x1.0p-53);

    ScriptedGenerator extremes({0, std::numeric_limits<std::uint64_t>::max()});
    EXPECT_EQ(uniform_double(extremes), 0.0);
    EXPECT_EQ(uniform_double(extremes), 1.0 - 0x1.0p-53);
}

TEST(UniformDoubleTest, MeanIsOneHalf) {
    Xoshiro256PlusPlus rng(11);
    constexpr int kSamples = 100000;
    double sum = 0;
    for (int i = 0; i < kSamples; ++i) {
        sum += uniform_double(rng);
    }
    // Standard deviation of the mean: sqrt(1/12 / n) ~ 0.0009.
    EXPECT_NEAR(sum / kSamples, 0.5, 0.005);
}

TEST(BernoulliTest, ProbabilityLimitsAndFrequency) {
    ScriptedGenerator extremes({std::numeric_limits<std::uint64_t>::max(), 0, 0});
    EXPECT_TRUE(bernoulli(extremes, 1.0));
    EXPECT_FALSE(bernoulli(extremes, 0.0));
    EXPECT_FALSE(bernoulli(extremes, -1.0));

    Xoshiro256PlusPlus rng(13);
    int hits = 0;
    constexpr int kSamples = 100000;
    for (int i = 0; i < kSamples; ++i) {
        hits += bernoulli(rng, 0.25) ? 1 : 0;
    }
    EXPECT_NEAR(hits, kSamples / 4, 1000); // sigma ~ 137
}

// --- shuffle / fill_random ---------------------------------------------------------------------

TEST(ShuffleTest, KnownAnswer) {
    Xoshiro256PlusPlus rng(42);
    std::array<int, 10> items = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    shuffle(rng, items);
    EXPECT_EQ(items, (std::array<int, 10>{5, 3, 1, 0, 9, 6, 4, 7, 2, 8}));
}

TEST(ShuffleTest, IsAPermutationOfAnyRange) {
    Xoshiro256PlusPlus rng(1);
    std::vector<int> empty;
    shuffle(rng, empty);
    std::vector<int> one = {7};
    shuffle(rng, one);
    EXPECT_EQ(one, std::vector<int>{7});

    std::vector<int> values(1000);
    for (int i = 0; i < 1000; ++i) {
        values[static_cast<std::size_t>(i)] = i;
    }
    std::vector<int> shuffled = values;
    shuffle(rng, std::span<int>(shuffled).subspan(10)); // a span works too
    EXPECT_TRUE(std::equal(shuffled.begin(), shuffled.begin() + 10, values.begin()));
    EXPECT_NE(shuffled, values);
    std::ranges::sort(shuffled);
    EXPECT_EQ(shuffled, values);
}

TEST(ShuffleTest, AllPermutationsAreEquallyLikely) {
    // 4 items, 24 permutations; chi-square with 23 degrees of freedom, 0.1% critical value 49.7.
    Xoshiro256PlusPlus rng(99);
    std::map<std::array<int, 4>, int> counts;
    constexpr int kSamples = 48000;
    for (int i = 0; i < kSamples; ++i) {
        std::array<int, 4> items = {0, 1, 2, 3};
        shuffle(rng, items);
        ++counts[items];
    }
    ASSERT_EQ(counts.size(), 24U);
    double chi_square = 0;
    constexpr double kExpected = kSamples / 24.0;
    for (const auto& [permutation, count] : counts) {
        chi_square += (count - kExpected) * (count - kExpected) / kExpected;
    }
    EXPECT_LT(chi_square, 49.7);
}

TEST(FillRandomTest, LittleEndianWordsAndTail) {
    Xoshiro256PlusPlus rng(42);
    std::array<std::byte, 13> bytes{};
    fill_random(rng, bytes);
    const std::array<unsigned, 13> expected = {0x9f, 0x68, 0x76, 0x44, 0x4f, 0x4d, 0x76,
                                               0xd0, 0x91, 0x37, 0x6f, 0x57, 0x74};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        EXPECT_EQ(static_cast<unsigned>(bytes[i]), expected[i]) << i;
    }

    // unsigned char buffers (e.g. std::uint8_t ids) work directly; an empty span consumes
    // nothing.
    Xoshiro256PlusPlus again(42);
    std::array<std::uint8_t, 13> ids{};
    fill_random(again, std::span<std::uint8_t>{});
    fill_random(again, ids);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        EXPECT_EQ(ids[i], expected[i]) << i;
    }
}

} // namespace
} // namespace degitx
