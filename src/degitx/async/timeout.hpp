#pragma once

// Time limits for tasks: with_timeout(task, d), with_deadline(task, t).
//
//   DEGITX_CO_TRY_ASSIGN(Response response, co_await async::with_timeout(fetch(url), 10s));
//
// The task runs with its own stop source, linked to the caller's cancellation. When the time is
// up, the task is cancelled: its pending wait completes with Errc::cancelled, it returns, and
// with_timeout reports Errc::timed_out instead of that cancellation. The task always finishes
// before with_timeout does (nothing keeps running in the background), so a task that ignores
// cancellation is not cut short. A result that arrives despite the expiry is kept. Cancellation
// of the caller reaches the task and is reported as Errc::cancelled.
//
// T must be Status or Result<U>: a task that cannot report an error cannot report a timeout.
//
// The overloads with a StopToken also cancel the task when stop is requested through `also`
// (reported as Errc::cancelled): one operation of a task can be cut short on its own, e.g. a
// server's wait for the next request when it stops, without cancelling the whole task.

#include <degitx/async/clock.hpp>
#include <degitx/async/event_loop.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/result.hpp>

#include <coroutine>
#include <type_traits>
#include <utility>

namespace degitx::async {

namespace detail {

template <class T>
class TimeoutAwaiter {
public:
    TimeoutAwaiter(Task<T> task, Clock::Duration delay, Clock::TimePoint deadline, bool relative,
                   StopToken also) noexcept
        : task_(std::move(task)),
          delay_(delay),
          deadline_(deadline),
          relative_(relative),
          also_(also) {}
    TimeoutAwaiter(const TimeoutAwaiter&) = delete;
    TimeoutAwaiter& operator=(const TimeoutAwaiter&) = delete;
    TimeoutAwaiter(TimeoutAwaiter&&) = delete;
    TimeoutAwaiter& operator=(TimeoutAwaiter&&) = delete;
    ~TimeoutAwaiter() = default;

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }

    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> awaiting) {
        const PromiseBase& parent = promise_of(awaiting);
        EventLoop& loop = parent.loop();
        // A cancelled caller cancels the task (at once if it already is).
        constexpr StopRegistration::Fn kStop = [](void* context) noexcept {
            static_cast<TimeoutAwaiter*>(context)->source_.request_stop();
        };
        link_.attach(parent.stop_token(), kStop, this);
        also_link_.attach(also_, kStop, this);
        const Clock::TimePoint deadline = relative_ ? loop.clock().now() + delay_ : deadline_;
        timer_ = loop.add_timer_at(deadline, [this] {
            expired_ = true;
            source_.request_stop();
        });
        const auto child = TaskAccess::handle(task_);
        child.promise().bind(loop, source_.token());
        child.promise().set_continuation(awaiting);
        return !child.promise().start_inline(child);
    }

    T await_resume() {
        timer_.release();
        link_.detach();
        also_link_.detach();
        T result = TaskAccess::handle(task_).promise().take();
        if (expired_ && result == Errc::cancelled) {
            return Errc::timed_out;
        }
        return result;
    }

private:
    Task<T> task_;
    Clock::Duration delay_;
    Clock::TimePoint deadline_;
    bool relative_;
    bool expired_ = false;
    StopToken also_;
    StopSource source_;
    // Declared after the source: unregistered first.
    Timer timer_;
    StopRegistration link_;
    StopRegistration also_link_;
};

} // namespace detail

// Runs `task` with a time limit of `timeout` (from the start). See the file comment.
template <class T>
    requires(degitx::detail::kIsResult<T>)
Task<T> with_timeout(Task<T> task, Clock::Duration timeout) {
    co_return co_await detail::TimeoutAwaiter<T>(std::move(task), timeout, Clock::TimePoint{}, true,
                                                 StopToken{});
}

// with_timeout, also cancelled through `also` (see the file comment).
template <class T>
    requires(degitx::detail::kIsResult<T>)
Task<T> with_timeout(Task<T> task, Clock::Duration timeout, StopToken also) {
    co_return co_await detail::TimeoutAwaiter<T>(std::move(task), timeout, Clock::TimePoint{}, true,
                                                 also);
}

// Runs `task` until `deadline` on the loop's clock. See the file comment.
template <class T>
    requires(degitx::detail::kIsResult<T>)
Task<T> with_deadline(Task<T> task, Clock::TimePoint deadline) {
    co_return co_await detail::TimeoutAwaiter<T>(std::move(task), Clock::Duration::zero(), deadline,
                                                 false, StopToken{});
}

// with_deadline, also cancelled through `also` (see the file comment).
template <class T>
    requires(degitx::detail::kIsResult<T>)
Task<T> with_deadline(Task<T> task, Clock::TimePoint deadline, StopToken also) {
    co_return co_await detail::TimeoutAwaiter<T>(std::move(task), Clock::Duration::zero(), deadline,
                                                 false, also);
}

} // namespace degitx::async
