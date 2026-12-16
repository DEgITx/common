#pragma once

// Suspending a task for a while: co_await sleep_for(d) / sleep_until(t).
//
//   while (true) {
//       DEGITX_CO_TRY(co_await async::sleep_for(30s));      // Errc::cancelled ends the loop
//       send_keepalive();
//   }
//
// The time comes from the loop's clock (EventLoopOptions::clock), so tests can drive sleeps with
// a ManualClock. Result: Status: OK when the time has come, Errc::cancelled when the task is
// cancelled before or during the sleep (resuming in the iteration of the request).

#include <degitx/async/clock.hpp>
#include <degitx/async/event_loop.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <coroutine>

namespace degitx::async {

namespace detail {

class SleepAwaiter {
public:
    SleepAwaiter(Clock::Duration delay, Clock::TimePoint deadline, bool relative) noexcept
        : delay_(delay), deadline_(deadline), relative_(relative) {}
    SleepAwaiter(const SleepAwaiter&) = delete;
    SleepAwaiter& operator=(const SleepAwaiter&) = delete;
    SleepAwaiter(SleepAwaiter&&) = delete;
    SleepAwaiter& operator=(SleepAwaiter&&) = delete;
    ~SleepAwaiter() = default;

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }

    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> awaiting) {
        return start(promise_of(awaiting), awaiting);
    }

    [[nodiscard]] Status await_resume() const noexcept { return status_; }

private:
    [[nodiscard]] DEGITX_API bool start(const PromiseBase& promise,
                                        std::coroutine_handle<> awaiting);

    Clock::Duration delay_;
    Clock::TimePoint deadline_;
    bool relative_;
    Status status_;
    std::coroutine_handle<> handle_;
    EventLoop* loop_ = nullptr;
    Timer timer_;
    StopRegistration stop_;
};

} // namespace detail

// co_await sleep_for(delay): Status (see the file comment). A zero or negative delay still
// suspends until the next loop iteration.
[[nodiscard]] inline detail::SleepAwaiter sleep_for(Clock::Duration delay) noexcept {
    return {delay, Clock::TimePoint{}, true};
}

// co_await sleep_until(deadline): Status. `deadline` is on the loop's clock.
[[nodiscard]] inline detail::SleepAwaiter sleep_until(Clock::TimePoint deadline) noexcept {
    return {Clock::Duration::zero(), deadline, false};
}

} // namespace degitx::async
