#pragma once

// The time source of an event loop: the monotonic system clock, or a ManualClock that tests
// advance by hand so timer behaviour is deterministic.
//
//   async::ManualClock clock;
//   auto loop = async::EventLoop::create({.clock = &clock});
//   Timer t = (*loop)->add_timer(5s, [&] { fired = true; });
//   clock.advance(5s);
//   (*loop)->run_once(0s);                     // fires now, without sleeping five seconds
//
// Thread-safety: now() may be called from any thread; ManualClock's setters too.

#include <degitx/core/export.hpp>

#include <atomic>
#include <chrono>

namespace degitx::async {

// Exported as a whole (<degitx/core/export.hpp>): consumers derive from it, so its vtable and
// type_info must be shared across the library boundary.
class DEGITX_API Clock {
public:
    using Duration = std::chrono::steady_clock::duration;
    using TimePoint = std::chrono::steady_clock::time_point;

    Clock() = default;
    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;
    Clock(Clock&&) = delete;
    Clock& operator=(Clock&&) = delete;
    virtual ~Clock();

    [[nodiscard]] virtual TimePoint now() const noexcept = 0;

    // True if time moves only when told to. An event loop then never sleeps waiting for a timer
    // deadline (it would wait in real time for a clock that does not move): due timers fire on
    // the next iteration, others only after the clock is advanced.
    [[nodiscard]] virtual bool is_manual() const noexcept { return false; }
};

// std::chrono::steady_clock. Lives for the whole process.
[[nodiscard]] DEGITX_API Clock& steady_clock() noexcept;

// A clock that stands still until set() or advance(). Starts at an arbitrary point well after
// the epoch, so time_point arithmetic in tests does not underflow.
class ManualClock final : public Clock {
public:
    ManualClock() noexcept = default;
    explicit ManualClock(TimePoint start) noexcept : now_(start.time_since_epoch().count()) {}

    [[nodiscard]] TimePoint now() const noexcept override {
        return TimePoint(Duration(now_.load(std::memory_order_acquire)));
    }
    [[nodiscard]] bool is_manual() const noexcept override { return true; }

    void set(TimePoint now) noexcept {
        now_.store(now.time_since_epoch().count(), std::memory_order_release);
    }
    void advance(Duration amount) noexcept {
        now_.fetch_add(amount.count(), std::memory_order_acq_rel);
    }

private:
    static constexpr Duration kStart = std::chrono::hours(24);

    std::atomic<Duration::rep> now_{kStart.count()};
};

} // namespace degitx::async
