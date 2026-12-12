#pragma once

// Stopwatch: elapsed time on a monotonic clock, for measurements, timeouts and log output.
//
//   Stopwatch watch;                 // starts now
//   ...
//   log("took {}", watch.elapsed()); // steady_clock::duration
//   watch.elapsed_seconds();         // double
//   auto lap = watch.lap();          // elapsed time, and restart
//
// BasicStopwatch<Clock> takes any clock with a static now() (a manual test clock, for example).
// Not thread-safe; copying copies the start point.

#include <chrono>

namespace degitx {

template <class Clock>
class BasicStopwatch {
public:
    BasicStopwatch() noexcept(noexcept(Clock::now())) : start_(Clock::now()) {}

    void restart() noexcept(noexcept(Clock::now())) { start_ = Clock::now(); }

    [[nodiscard]] typename Clock::duration elapsed() const noexcept(noexcept(Clock::now())) {
        return Clock::now() - start_;
    }

    // The elapsed time converted (truncated) to `Duration`:
    // elapsed_as<std::chrono::milliseconds>().
    template <class Duration>
    [[nodiscard]] Duration elapsed_as() const noexcept(noexcept(Clock::now())) {
        return std::chrono::duration_cast<Duration>(elapsed());
    }

    [[nodiscard]] double elapsed_seconds() const noexcept(noexcept(Clock::now())) {
        return std::chrono::duration<double>(elapsed()).count();
    }

    // The elapsed time, restarting at the same instant (no time is lost between laps).
    typename Clock::duration lap() noexcept(noexcept(Clock::now())) {
        const typename Clock::time_point now = Clock::now();
        const typename Clock::duration result = now - start_;
        start_ = now;
        return result;
    }

    [[nodiscard]] typename Clock::time_point start_time() const noexcept { return start_; }

private:
    typename Clock::time_point start_;
};

using Stopwatch = BasicStopwatch<std::chrono::steady_clock>;

} // namespace degitx
