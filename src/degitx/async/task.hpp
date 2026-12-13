#pragma once

// Task<T>: a coroutine that runs on an event loop and produces a T.
//
//   async::Task<Result<std::string>> fetch(Connection& c) {
//       DEGITX_CO_TRY(co_await c.send_request());
//       DEGITX_CO_TRY_ASSIGN(std::string body, co_await c.read_body());
//       co_return body;
//   }
//   std::string text = async::sync_wait(*loop, fetch(c)).value();   // drives the loop
//
// A task is lazy: it starts when awaited (co_await std::move(task)), spawned into a TaskScope,
// or run by sync_wait(). It is move-only and awaited at most once; destroying a task that has
// not started destroys its frame without running it. A task that completes without suspending
// returns to its awaiter like a function call, so loops of such awaits keep a flat stack; one
// that suspends resumes its awaiter later by symmetric transfer. Recursion (a task awaiting a
// task that awaits ...) uses stack per level, like ordinary recursion.
//
// Context: a task runs on the loop of whoever started it and uses the cancellation of its
// starter: an awaited task inherits both from the awaiting task, a spawned task gets the scope's
// loop and stop token. co_await current_loop() / current_stop_token() read them. A task may move
// to another loop with co_await resume_on(other); it then finishes there, and whoever awaited it
// still resumes on its own loop. While away from the loop it started on, it observes no
// cancellation (the stop source belongs to that loop's thread, ADR 0007).
//
// Errors are values (T is usually Result<U> or Status); exceptions are not used, and one that
// escapes a task terminates the process.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/result.hpp>

#include <coroutine>
#include <cstdint>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>

namespace degitx::async {

template <class T = void>
class Task;

namespace detail {

class PromiseBase;

// Called when a task with a completion hook finishes (spawned tasks, when_all and when_any
// children, sync_wait) instead of resuming an awaiter. Returns the coroutine to resume next, or
// a null or noop handle for none. Never destroys `done`: a detached task's frame is destroyed by
// the final awaiter (`done` is null then).
using CompletionFn = std::coroutine_handle<> (*)(void* context,
                                                 std::coroutine_handle<> done) noexcept;

class FinalAwaiter {
public:
    explicit FinalAwaiter(PromiseBase& promise) noexcept : promise_(&promise) {}

    [[nodiscard]] bool await_ready() const noexcept;
    template <class Promise>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<Promise> self) noexcept;
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    void await_resume() const noexcept {}

private:
    PromiseBase* promise_;
};

// The part of a task's promise that does not depend on T: where the task runs and what
// happens when it finishes.
class PromiseBase {
public:
    PromiseBase() noexcept = default;
    PromiseBase(const PromiseBase&) = delete;
    PromiseBase& operator=(const PromiseBase&) = delete;
    PromiseBase(PromiseBase&&) = delete;
    PromiseBase& operator=(PromiseBase&&) = delete;
    ~PromiseBase() = default;

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] std::suspend_always initial_suspend() const noexcept { return {}; }
    [[nodiscard]] FinalAwaiter final_suspend() noexcept { return FinalAwaiter(*this); }
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[noreturn]] void unhandled_exception() const noexcept { std::terminate(); }

    // The loop the task runs on now.
    [[nodiscard]] EventLoop& loop() const noexcept { return *loop_; }
    // The task's cancellation; none while it runs away from the loop it started on.
    [[nodiscard]] StopToken stop_token() const noexcept {
        return loop_ == home_ ? stop_ : StopToken{};
    }

    // Before the task starts: it runs on `loop`, cancelled through `stop`.
    void bind(EventLoop& loop, StopToken stop) noexcept {
        loop_ = &loop;
        home_ = &loop;
        stop_ = stop;
    }
    void set_continuation(std::coroutine_handle<> continuation) noexcept {
        continuation_ = continuation;
    }
    // `detached`: nobody owns the frame; it is destroyed when the task finishes.
    void set_completion(CompletionFn fn, void* context, bool detached = false) noexcept {
        completion_ = fn;
        completion_context_ = context;
        detached_ = detached;
    }
    void migrate(EventLoop& loop) noexcept { loop_ = &loop; }

    [[nodiscard]] bool away_from_home() const noexcept { return loop_ != home_; }
    [[nodiscard]] EventLoop& home() const noexcept { return *home_; }
    [[nodiscard]] bool detached() const noexcept { return detached_; }

    // On the home loop, once the task is done: what runs next (may be null). A task finishing
    // during start_inline() returns to it instead of resuming the awaiter.
    [[nodiscard]] std::coroutine_handle<> finish(std::coroutine_handle<> self) noexcept {
        if (completion_ != nullptr) {
            return completion_(completion_context_, self);
        }
        if (phase_ == Phase::starting) {
            phase_ = Phase::finished;
            return {};
        }
        return continuation_;
    }

    // Runs the (bound, not started) task `self` until it first suspends or finishes; true if it
    // finished. The awaiter then continues without suspending, so a loop of awaits that
    // complete synchronously keeps a flat stack on every compiler and optimization level
    // (symmetric transfer alone needs a guaranteed tail call, which GCC omits at -O0). A task
    // that suspended resumes its awaiter later by symmetric transfer.
    [[nodiscard]] bool start_inline(std::coroutine_handle<> self) noexcept {
        phase_ = Phase::starting;
        self.resume();
        const bool finished = phase_ == Phase::finished;
        phase_ = Phase::running;
        return finished;
    }

private:
    enum class Phase : std::uint8_t {
        running,
        starting,
        finished
    };

    std::coroutine_handle<> continuation_;
    CompletionFn completion_ = nullptr;
    void* completion_context_ = nullptr;
    EventLoop* loop_ = nullptr;
    EventLoop* home_ = nullptr;
    StopToken stop_;
    bool detached_ = false;
    Phase phase_ = Phase::running;
};

// The promise of the awaiting coroutine, for awaiters that need its loop or stop token.
template <class Promise>
[[nodiscard]] PromiseBase& promise_of(std::coroutine_handle<Promise> handle) noexcept {
    static_assert(std::is_base_of_v<PromiseBase, Promise>,
                  "degitx::async awaitables can only be awaited inside a degitx::async::Task");
    return handle.promise();
}

// A detached task at home does not suspend at the end: the coroutine then destroys its own
// frame. (Destroying it inside await_suspend instead is not portable: MSVC stores the handle
// await_suspend returns in the frame, after the call.) Whoever waited for it resumes later in
// the iteration.
inline bool FinalAwaiter::await_ready() const noexcept {
    if (!promise_->detached() || promise_->away_from_home()) {
        return false;
    }
    const std::coroutine_handle<> next = promise_->finish({});
    if (next) {
        promise_->home().defer([next] { next.resume(); });
    }
    return true;
}

template <class Promise>
std::coroutine_handle<> FinalAwaiter::await_suspend(std::coroutine_handle<Promise> self) noexcept {
    PromiseBase& promise = self.promise();
    if (promise.away_from_home()) {
        // Finish where the awaiter (or scope) lives. The frame is not touched after the post:
        // the home loop may resume or destroy it at once.
        promise.home().post([self] {
            PromiseBase& at_home = self.promise();
            const bool detached = at_home.detached();
            const std::coroutine_handle<> next = at_home.finish(
                detached ? std::coroutine_handle<>() : std::coroutine_handle<>(self));
            if (detached) {
                self.destroy();
            }
            if (next) {
                next.resume();
            }
        });
        return std::noop_coroutine();
    }
    const std::coroutine_handle<> next = promise.finish(self);
    return next ? next : std::noop_coroutine();
}

template <class T>
class TaskPromise final : public PromiseBase {
public:
    [[nodiscard]] Task<T> get_return_object() noexcept;

    template <class U = T>
        requires std::is_constructible_v<T, U&&>
    void return_value(U&& value) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
        value_.emplace(std::forward<U>(value));
    }

    // After the task finished (co_return set the value).
    [[nodiscard]] T take() noexcept(std::is_nothrow_move_constructible_v<T>) {
        DEGITX_ASSERT(value_.has_value());
        return std::move(*value_); // NOLINT(bugprone-unchecked-optional-access): see above
    }
    [[nodiscard]] const T& peek() const noexcept {
        DEGITX_ASSERT(value_.has_value());
        return *value_; // NOLINT(bugprone-unchecked-optional-access): see above
    }

private:
    std::optional<T> value_;
};

template <>
class TaskPromise<void> final : public PromiseBase {
public:
    [[nodiscard]] Task<void> get_return_object() noexcept;
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    void return_void() const noexcept {}
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    void take() const noexcept {}
};

template <class T>
class TaskAwaiter {
public:
    explicit TaskAwaiter(std::coroutine_handle<TaskPromise<T>> child) noexcept : child_(child) {}

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }

    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> parent) noexcept {
        const PromiseBase& parent_promise = promise_of(parent);
        TaskPromise<T>& promise = child_.promise();
        promise.bind(parent_promise.loop(), parent_promise.stop_token());
        promise.set_continuation(parent);
        return !promise.start_inline(child_);
    }

    T await_resume() noexcept(std::is_void_v<T> || std::is_nothrow_move_constructible_v<T>) {
        return child_.promise().take();
    }

private:
    std::coroutine_handle<TaskPromise<T>> child_;
};

// The library's access to a task's coroutine (TaskScope, sync_wait, when_all, ...).
struct TaskAccess {
    template <class T>
    [[nodiscard]] static std::coroutine_handle<TaskPromise<T>>
    handle(const Task<T>& task) noexcept {
        return task.handle_;
    }
    template <class T>
    [[nodiscard]] static std::coroutine_handle<TaskPromise<T>> release(Task<T>& task) noexcept {
        return std::exchange(task.handle_, {});
    }
};

} // namespace detail

template <class T>
class [[nodiscard]] Task {
public:
    using promise_type = detail::TaskPromise<T>;
    using value_type = T;

    // An empty task (not valid()).
    Task() noexcept = default;
    Task(Task&& other) noexcept : handle_(std::exchange(other.handle_, {})) {}
    Task& operator=(Task&& other) noexcept {
        if (this != &other) {
            reset();
            handle_ = std::exchange(other.handle_, {});
        }
        return *this;
    }
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;
    ~Task() { reset(); }

    [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(handle_); }

    // Starts the task and resumes the awaiting task with its result. Rvalues only: a task is
    // awaited once (co_await std::move(task), or co_await make_task()).
    [[nodiscard]] detail::TaskAwaiter<T> operator co_await() && noexcept {
        DEGITX_ASSERT_MSG(handle_, "co_await on an empty Task");
        return detail::TaskAwaiter<T>(handle_);
    }

private:
    friend promise_type;
    friend struct detail::TaskAccess;

    explicit Task(std::coroutine_handle<promise_type> handle) noexcept : handle_(handle) {}

    void reset() noexcept {
        if (handle_) {
            handle_.destroy();
            handle_ = {};
        }
    }

    std::coroutine_handle<promise_type> handle_;
};

namespace detail {

template <class T>
Task<T> TaskPromise<T>::get_return_object() noexcept {
    return Task<T>(std::coroutine_handle<TaskPromise>::from_promise(*this));
}

inline Task<void> TaskPromise<void>::get_return_object() noexcept {
    return Task<void>(std::coroutine_handle<TaskPromise>::from_promise(*this));
}

class CurrentLoopAwaiter {
public:
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> handle) noexcept {
        loop_ = &promise_of(handle).loop();
        return false; // never suspends: only reads the promise
    }
    [[nodiscard]] EventLoop& await_resume() const noexcept { return *loop_; }

private:
    EventLoop* loop_ = nullptr;
};

class CurrentStopTokenAwaiter {
public:
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> handle) noexcept {
        token_ = promise_of(handle).stop_token();
        return false;
    }
    [[nodiscard]] StopToken await_resume() const noexcept { return token_; }

private:
    StopToken token_;
};

class YieldAwaiter {
public:
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    template <class Promise>
    void await_suspend(std::coroutine_handle<Promise> handle) {
        promise_of(handle).loop().defer([handle] { handle.resume(); });
    }
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    void await_resume() const noexcept {}
};

class ResumeOnAwaiter {
public:
    explicit ResumeOnAwaiter(EventLoop& target) noexcept : target_(&target) {}

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    template <class Promise>
    bool await_suspend(std::coroutine_handle<Promise> handle) {
        PromiseBase& promise = promise_of(handle);
        if (&promise.loop() == target_) {
            return false;
        }
        // Before the post: the target thread may resume the task at once.
        promise.migrate(*target_);
        target_->post([handle] { handle.resume(); });
        return true;
    }
    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    void await_resume() const noexcept {}

private:
    EventLoop* target_;
};

} // namespace detail

// co_await current_loop(): the loop the task runs on.
[[nodiscard]] inline detail::CurrentLoopAwaiter current_loop() noexcept {
    return {};
}

// co_await current_stop_token(): the task's cancellation (see the file comment).
[[nodiscard]] inline detail::CurrentStopTokenAwaiter current_stop_token() noexcept {
    return {};
}

// co_await yield(): lets the loop run its other ready work (I/O, timers, tasks) first. The task
// continues in the next loop iteration, which does not wait.
[[nodiscard]] inline detail::YieldAwaiter yield() noexcept {
    return {};
}

// co_await resume_on(loop): continues the task on `loop`'s thread (immediately if it is already
// there). Coming back is another resume_on. A task that ends away from its starting loop still
// hands its result over on that loop.
[[nodiscard]] inline detail::ResumeOnAwaiter resume_on(EventLoop& loop) noexcept {
    return detail::ResumeOnAwaiter(loop);
}

// Runs `task` on `loop` until it completes and returns its result; `stop` cancels it. Drives
// the loop with run_once() on the calling thread, which becomes the loop thread: for main(),
// tests and tools, not for use inside a task or a loop callback (DEGITX_CHECK). Other work on the
// loop (spawned tasks, callbacks) runs meanwhile and may still be pending afterwards. A failure
// of the OS wait inside the loop is fatal here (DEGITX_CHECK), as no result could be returned.
template <class T>
T sync_wait(EventLoop& loop, Task<T> task, StopToken stop = {}) {
    DEGITX_CHECK_MSG(task.valid(), "sync_wait on an empty Task");
    bool done = false;
    const auto handle = detail::TaskAccess::handle(task);
    handle.promise().bind(loop, stop);
    handle.promise().set_completion(
        [](void* context, std::coroutine_handle<>) noexcept -> std::coroutine_handle<> {
            *static_cast<bool*>(context) = true;
            return std::noop_coroutine();
        },
        &done);
    loop.defer([handle] { handle.resume(); });
    while (!done) {
        const Result<std::size_t> ran = loop.run_once();
        DEGITX_CHECK_MSG(ran.has_value(), "sync_wait: the event loop failed: {}", ran.error());
    }
    return handle.promise().take();
}

} // namespace degitx::async
