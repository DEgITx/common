// Ewma, WindowedFilter (WindowedMax / WindowedMin) and RateMeter.

#include <degitx/core/ewma.hpp>
#include <degitx/core/random.hpp>
#include <degitx/core/rate_meter.hpp>
#include <degitx/core/windowed_filter.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <deque>
#include <utility>

namespace degitx {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// --- Ewma -------------------------------------------------------------------------------------

TEST(EwmaTest, FirstSampleIsTakenAsIs) {
    Ewma average(0.25);
    EXPECT_FALSE(average.has_value());
    EXPECT_EQ(average.value(), 0.0);
    average.add(100.0);
    EXPECT_TRUE(average.has_value());
    EXPECT_EQ(average.value(), 100.0);
    average.add(200.0);
    EXPECT_DOUBLE_EQ(average.value(), 125.0);
    average.reset();
    EXPECT_FALSE(average.has_value());
    average.add(7.0);
    EXPECT_EQ(average.value(), 7.0);
}

TEST(EwmaTest, ConvergesToAStep) {
    Ewma average(1.0 / 8);
    average.add(0.0);
    for (int i = 0; i < 8; ++i) {
        average.add(1.0);
    }
    EXPECT_NEAR(average.value(), 1.0 - std::pow(7.0 / 8, 8), 1e-12); // ~66%
    for (int i = 0; i < 200; ++i) {
        average.add(1.0);
    }
    EXPECT_NEAR(average.value(), 1.0, 1e-9);
    Ewma latest(1.0); // weight 1: the last sample
    latest.add(3.0);
    latest.add(5.0);
    EXPECT_EQ(latest.value(), 5.0);
}

TEST(EwmaDeathTest, WeightOutOfRangeIsChecked) {
    EXPECT_DEATH_IF_SUPPORTED(Ewma(0.0), "outside");
    EXPECT_DEATH_IF_SUPPORTED(Ewma(1.5), "outside");
}

// --- WindowedFilter -----------------------------------------------------------------------------

TEST(WindowedFilterTest, MaxOverTicks) {
    WindowedMax<int, std::uint64_t> max(10); // a window of 10 ticks
    EXPECT_FALSE(max.has_value());
    max.update(5, 0);
    EXPECT_EQ(max.best(), 5);
    max.update(3, 1);
    max.update(8, 2);
    EXPECT_EQ(max.best(), 8);
    max.update(1, 11);
    EXPECT_EQ(max.best(), 8); // 8 was at tick 2: still within 10 ticks of 11
    max.update(1, 13);
    EXPECT_LT(max.best(), 8); // 8 expired
    max.update(2, 30);
    EXPECT_EQ(max.best(), 2); // everything else expired
}

TEST(WindowedFilterTest, MinOverTime) {
    WindowedMin<std::chrono::microseconds> min_rtt(10s);
    const Clock::time_point start{};
    min_rtt.update(50ms, start);
    min_rtt.update(40ms, start + 1s);
    min_rtt.update(60ms, start + 2s);
    EXPECT_EQ(min_rtt.best(), 40ms);
    min_rtt.update(70ms, start + 12s);
    EXPECT_GE(min_rtt.best(), 60ms); // 40 ms expired
    min_rtt.reset(30ms, start + 13s);
    EXPECT_EQ(min_rtt.best(), 30ms);
}

// Against a brute-force maximum over the window, with samples every tick: the filter's answer
// is never better than the true maximum, equals it when the true maximum is the newest sample,
// and is never worse than every sample of the last quarter window.
TEST(WindowedFilterTest, BoundedByTheTrueWindowMaximum) {
    constexpr std::uint64_t kWindow = 40;
    WindowedMax<std::uint64_t, std::uint64_t> filter(kWindow);
    std::deque<std::pair<std::uint64_t, std::uint64_t>> recent; // (tick, value)
    Xoshiro256PlusPlus rng(9);
    for (std::uint64_t tick = 0; tick < 20000; ++tick) {
        const std::uint64_t value = uniform_below(rng, 1000) + (tick / 500 % 2) * 500;
        filter.update(value, tick);
        recent.emplace_back(tick, value);
        while (tick - recent.front().first > kWindow) {
            recent.pop_front();
        }
        std::uint64_t truth = 0;
        std::uint64_t quarter_max = 0;
        for (const auto& [t, v] : recent) {
            truth = (std::max)(truth, v);
            if (tick - t <= kWindow / 4) {
                quarter_max = (std::max)(quarter_max, v);
            }
        }
        ASSERT_LE(filter.best(), truth) << tick;
        ASSERT_GE(filter.best(), quarter_max) << tick;
        ASSERT_GE(filter.best(), value);
    }
}

// --- RateMeter ----------------------------------------------------------------------------------

TEST(RateMeterTest, SteadyRate) {
    RateMeter meter(5s, 10);
    const Clock::time_point start{};
    EXPECT_EQ(meter.rate(start), 0.0);
    for (int ms = 0; ms <= 10000; ms += 100) {
        meter.add(100, start + std::chrono::milliseconds(ms)); // 1000 per second
    }
    const double rate = meter.rate(start + 10s);
    EXPECT_NEAR(rate, 1000.0, 50.0);
    EXPECT_EQ(meter.total(), 101U * 100U);
    EXPECT_EQ(meter.window(), 5s);
}

TEST(RateMeterTest, DropsToZeroAfterAQuietWindow) {
    RateMeter meter(2s, 4);
    const Clock::time_point start{};
    meter.add(1000, start);
    EXPECT_GT(meter.rate(start + 1s), 0.0);
    EXPECT_EQ(meter.rate(start + 3s), 0.0);
    meter.add(10, start + 10s);
    EXPECT_GT(meter.rate(start + 10s), 0.0);
    EXPECT_LT(meter.rate(start + 10s), 1000.0);
}

TEST(RateMeterTest, StartUpUsesElapsedTimeButAtLeastOneBucket) {
    RateMeter meter(10s, 10); // 1 s buckets
    const Clock::time_point start{};
    meter.add(500, start);
    EXPECT_DOUBLE_EQ(meter.rate(start), 500.0);      // over one bucket, not over zero time
    EXPECT_DOUBLE_EQ(meter.rate(start + 2s), 250.0); // over the 2 s elapsed, not the window
    meter.reset();
    EXPECT_EQ(meter.total(), 0U);
    EXPECT_EQ(meter.rate(start + 2s), 0.0);
}

TEST(RateMeterTest, TimeGoingBackwardsCountsAsTheLatest) {
    RateMeter meter(1s, 10);
    const Clock::time_point start{};
    meter.add(100, start + 500ms);
    meter.add(100, start + 100ms); // earlier than the last add
    EXPECT_EQ(meter.total(), 200U);
    EXPECT_GT(meter.rate(start + 500ms), 0.0);
}

TEST(RateMeterDeathTest, WindowTooShortIsChecked) {
    using Meter = BasicRateMeter<std::chrono::time_point<Clock, std::chrono::seconds>>;
    EXPECT_DEATH_IF_SUPPORTED(Meter(std::chrono::seconds(5), 10), "at least one tick");
}

} // namespace
} // namespace degitx
