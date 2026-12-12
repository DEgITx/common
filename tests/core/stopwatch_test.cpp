#include <degitx/core/stopwatch.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <ratio>

namespace degitx {
namespace {

using namespace std::chrono_literals;

// A clock that moves only when told to.
struct ManualClock {
    using rep = std::int64_t;
    using period = std::nano;
    using duration = std::chrono::nanoseconds;
    using time_point = std::chrono::time_point<ManualClock>;

    static time_point now() noexcept { return current; }
    static void advance(duration step) noexcept { current += step; }

    static inline time_point current{};
};

TEST(StopwatchTest, MeasuresElapsedTime) {
    BasicStopwatch<ManualClock> watch;
    EXPECT_EQ(watch.elapsed(), 0ns);
    ManualClock::advance(1500ms);
    EXPECT_EQ(watch.elapsed(), 1500ms);
    EXPECT_EQ(watch.elapsed_as<std::chrono::seconds>(), 1s); // truncated
    EXPECT_DOUBLE_EQ(watch.elapsed_seconds(), 1.5);
}

TEST(StopwatchTest, LapRestartsWithoutLosingTime) {
    BasicStopwatch<ManualClock> watch;
    const auto start = watch.start_time();
    ManualClock::advance(10ms);
    EXPECT_EQ(watch.lap(), 10ms);
    ManualClock::advance(5ms);
    EXPECT_EQ(watch.lap(), 5ms);
    EXPECT_EQ(watch.start_time() - start, 15ms);
    ManualClock::advance(1ms);
    watch.restart();
    EXPECT_EQ(watch.elapsed(), 0ns);
}

TEST(StopwatchTest, SteadyClockStopwatchAdvances) {
    const Stopwatch watch;
    const auto first = watch.elapsed();
    EXPECT_GE(first.count(), 0);
    EXPECT_GE(watch.elapsed(), first);
}

} // namespace
} // namespace degitx
