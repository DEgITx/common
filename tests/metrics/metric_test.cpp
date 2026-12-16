#include <degitx/metrics/metric.hpp>

#include <gtest/gtest.h>
#include <support/joining_thread.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <thread>
#include <vector>

namespace degitx::metrics {
namespace {

using ::std::chrono::milliseconds;

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

TEST(CounterTest, CountsUpFromZero) {
    Counter counter;
    EXPECT_EQ(counter.value(), 0U);
    counter.inc();
    counter.inc(41);
    EXPECT_EQ(counter.value(), 42U);
}

TEST(CounterTest, WrapsAtTheTop) {
    Counter counter;
    counter.inc(std::numeric_limits<std::uint64_t>::max());
    counter.inc(2);
    EXPECT_EQ(counter.value(), 1U);
}

TEST(GaugeTest, SetsAddsAndSubtracts) {
    Gauge gauge;
    EXPECT_EQ(gauge.value(), 0.0);
    gauge.inc();
    gauge.inc();
    gauge.dec();
    EXPECT_EQ(gauge.value(), 1.0);
    gauge.add(2.5);
    gauge.sub(0.5);
    EXPECT_EQ(gauge.value(), 3.0);
    gauge.set(-7.25);
    EXPECT_EQ(gauge.value(), -7.25);
}

TEST(GaugeTest, AddTerminatesOnNaN) {
    Gauge gauge;
    gauge.set(kNaN);
    gauge.add(1.0); // the compare-and-swap compares bits, so NaN != NaN cannot loop forever
    EXPECT_TRUE(std::isnan(gauge.value()));
    gauge.set(kInf);
    gauge.add(-kInf);
    EXPECT_TRUE(std::isnan(gauge.value()));
}

TEST(HistogramTest, BucketsAreUpperInclusive) {
    constexpr std::array<double, 3> kBounds{1.0, 2.0, 5.0};
    Histogram histogram(kBounds);
    for (const double value : {0.5, 1.0, 1.5, 2.0, 4.0, 5.0, 5.5, 100.0}) {
        histogram.observe(value);
    }
    const HistogramSnapshot snapshot = histogram.snapshot();
    EXPECT_EQ(snapshot.cumulative, (std::vector<std::uint64_t>{2, 4, 6, 8}));
    EXPECT_EQ(snapshot.count, 8U);
    EXPECT_DOUBLE_EQ(snapshot.sum, 119.5);
    EXPECT_TRUE(std::ranges::equal(histogram.bounds(), kBounds));
}

TEST(HistogramTest, ExtremeValues) {
    constexpr std::array<double, 2> kBounds{-1.0, 1.0};
    Histogram histogram(kBounds);
    histogram.observe(-kInf);
    histogram.observe(kNaN); // ignored entirely
    histogram.observe(-1.0);
    histogram.observe(std::numeric_limits<double>::max());
    const HistogramSnapshot snapshot = histogram.snapshot();
    EXPECT_EQ(snapshot.cumulative, (std::vector<std::uint64_t>{2, 2, 3}));
    EXPECT_EQ(snapshot.count, 3U);
    EXPECT_EQ(snapshot.sum, -kInf);
}

TEST(HistogramTest, EmptyBoundsHaveOnlyTheInfBucket) {
    Histogram histogram(std::span<const double>{});
    histogram.observe(3.0);
    histogram.observe(-3.0);
    const HistogramSnapshot snapshot = histogram.snapshot();
    EXPECT_EQ(snapshot.cumulative, (std::vector<std::uint64_t>{2}));
    EXPECT_EQ(snapshot.count, 2U);
    EXPECT_EQ(snapshot.sum, 0.0);
}

TEST(HistogramTest, DefaultBucketsAndDurations) {
    Histogram histogram;
    EXPECT_TRUE(std::ranges::equal(histogram.bounds(), kDefaultBuckets));
    histogram.observe(milliseconds(5));                 // 0.005: the first bucket
    histogram.observe(std::chrono::microseconds(5100)); // 0.0051: the second
    histogram.observe(std::chrono::seconds(60));        // +Inf
    const HistogramSnapshot snapshot = histogram.snapshot();
    EXPECT_EQ(snapshot.cumulative.front(), 1U);
    EXPECT_EQ(snapshot.cumulative[1], 2U);
    EXPECT_EQ(snapshot.cumulative[kDefaultBuckets.size() - 1], 2U);
    EXPECT_EQ(snapshot.count, 3U);
    EXPECT_DOUBLE_EQ(snapshot.sum, 60.0101);
}

TEST(HistogramTest, RejectsInvalidBounds) {
    constexpr std::array<double, 2> kUnordered{2.0, 1.0};
    constexpr std::array<double, 2> kRepeated{1.0, 1.0};
    constexpr std::array<double, 2> kInfinite{1.0, kInf};
    constexpr std::array<double, 2> kNotANumber{kNaN, 1.0};
    EXPECT_DEATH_IF_SUPPORTED(Histogram{kUnordered}, "finite and strictly increasing");
    EXPECT_DEATH_IF_SUPPORTED(Histogram{kRepeated}, "finite and strictly increasing");
    EXPECT_DEATH_IF_SUPPORTED(Histogram{kInfinite}, "finite and strictly increasing");
    EXPECT_DEATH_IF_SUPPORTED(Histogram{kNotANumber}, "finite and strictly increasing");
}

TEST(BucketsTest, ValidBuckets) {
    EXPECT_TRUE(valid_buckets({}));
    EXPECT_TRUE(valid_buckets(kDefaultBuckets));
    constexpr std::array<double, 1> kSingle{-5.0};
    EXPECT_TRUE(valid_buckets(kSingle));
    constexpr std::array<double, 3> kDip{1.0, 3.0, 2.0};
    EXPECT_FALSE(valid_buckets(kDip));
}

TEST(BucketsTest, Linear) {
    EXPECT_EQ(linear_buckets(-1.0, 0.5, 5), (std::vector<double>{-1.0, -0.5, 0.0, 0.5, 1.0}));
    EXPECT_EQ(linear_buckets(10.0, 1.0, 1), (std::vector<double>{10.0}));
    // start + i * width, not repeated addition: 0.1 * 10 is exactly representable as 1.0 here.
    EXPECT_EQ(linear_buckets(0.0, 0.1, 11).back(), 1.0);
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(linear_buckets(0.0, 0.0, 3)), "linear_buckets");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(linear_buckets(0.0, 1.0, 0)), "linear_buckets");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(linear_buckets(0.0, 1e308, 3)), "overflow");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(linear_buckets(kNaN, 1.0, 3)), "overflow");
}

TEST(BucketsTest, Exponential) {
    EXPECT_EQ(exponential_buckets(0.001, 10.0, 4), (std::vector<double>{0.001, 0.01, 0.1, 1.0}));
    EXPECT_EQ(exponential_buckets(1.0, 2.0, 5), (std::vector<double>{1, 2, 4, 8, 16}));
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(exponential_buckets(0.0, 2.0, 3)),
                              "exponential_buckets");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(exponential_buckets(1.0, 1.0, 3)),
                              "exponential_buckets");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(exponential_buckets(1.0, 2.0, 0)),
                              "exponential_buckets");
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(exponential_buckets(1.0, 1e300, 3)), "overflow");
}

TEST(MetricConcurrencyTest, UpdatesFromManyThreadsAreNotLost) {
    constexpr int kThreads = 8;
    constexpr int kPerThread = 20000;
    constexpr std::array<double, 2> kBounds{1.0, 2.0};
    Counter counter;
    Gauge gauge;
    Histogram histogram(kBounds);
    {
        std::vector<test::JoiningThread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < kPerThread; ++i) {
                    counter.inc();
                    gauge.add(t % 2 == 0 ? 1.0 : 2.0);
                    histogram.observe(static_cast<double>(i % 3)); // 0, 1, 2
                }
            });
        }
    }
    constexpr std::uint64_t kTotal = std::uint64_t{kThreads} * kPerThread;
    EXPECT_EQ(counter.value(), kTotal);
    EXPECT_EQ(gauge.value(), 1.5 * static_cast<double>(kTotal)); // exact: small integers
    const HistogramSnapshot snapshot = histogram.snapshot();
    EXPECT_EQ(snapshot.count, kTotal);
    EXPECT_EQ(snapshot.cumulative.back(), kTotal);
    std::uint64_t zeros = 0;
    std::uint64_t ones = 0;
    for (int i = 0; i < kPerThread; ++i) {
        zeros += i % 3 == 0 ? 1U : 0U;
        ones += i % 3 == 1 ? 1U : 0U;
    }
    EXPECT_EQ(snapshot.cumulative[0], (zeros + ones) * kThreads);
    EXPECT_EQ(snapshot.sum,
              static_cast<double>((kTotal - (zeros + ones) * kThreads) * 2 + ones * kThreads));
}

} // namespace
} // namespace degitx::metrics
