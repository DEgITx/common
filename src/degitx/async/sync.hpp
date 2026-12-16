#pragma once

// Synchronization between the tasks of one event loop: Event, Semaphore, Mutex.
//
//   async::Event ready;
//   DEGITX_CO_TRY(co_await ready.wait());                 // until ready.set(), or cancelled
//
//   async::Semaphore slots(4);                             // at most 4 downloads at a time
//   DEGITX_CO_TRY(co_await slots.acquire());
//   const ScopeExit release([&] { slots.release(); });
//
//   async::Mutex mutex;
//   DEGITX_CO_TRY_ASSIGN(async::Mutex::Guard lock, co_await mutex.lock());
//
// Single-threaded: a primitive and every task using it belong to one loop thread (tasks of
// different loops or threads communicate through Channel). Waiting allocates nothing.
//
// Waiting is cancellable: a wait whose task is cancelled (before or during it) completes with
// Errc::cancelled without taking anything. Woken tasks resume in FIFO order, later in the same
// loop iteration, never inside set() / release() / unlock().
//
// Destroying a primitive while tasks wait on it is a checked failure.

#include <degitx/async/detail/wait_queue.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <coroutine>
#include <cstddef>
#include <optional>
#include <utility>

namespace degitx::async {

namespace detail {

// Suspends a task in `queue` unless it is already cancelled (then returns false and the
// waiter's state is cancelled). Cancellation removes it from the queue and resumes it.
[[nodiscard]] DEGITX_API bool suspend_local(Waiter& waiter, WaitQueue& queue,
                                            const PromiseBase& promise,
                                            std::coroutine_handle<> awaiting) noexcept;
// Resumes a waiter taken from its queue, as woken.
DEGITX_API void wake_local(Waiter& waiter) noexcept;

[[nodiscard]] inline Status local_status(const Waiter& waiter) noexcept {
    return waiter.state == WaitState::cancelled ? Status(Errc::cancelled) : Status();
}

} // namespace detail

// A manual-reset event: set() releases every waiting task and lets later waits pass until
// reset().
class Event {
public:
    class [[nodiscard]] WaitAwaiter {
    public:
        explicit WaitAwaiter(Event& event) noexcept : event_(&event) {}
        [[nodiscard]] bool await_ready() const noexcept { return event_->set_; }
        template <class Promise>
        bool await_suspend(std::coroutine_handle<Promise> awaiting) noexcept {
            return detail::suspend_local(waiter_, event_->waiters_, detail::promise_of(awaiting),
                                         awaiting);
        }
        [[nodiscard]] Status await_resume() const noexcept { return detail::local_status(waiter_); }

    private:
        Event* event_;
        detail::Waiter waiter_;
    };

    explicit Event(bool initially_set = false) noexcept : set_(initially_set) {}
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    Event(Event&&) = delete;
    Event& operator=(Event&&) = delete;
    DEGITX_API ~Event();

    // Sets the event and wakes every waiting task.
    DEGITX_API void set() noexcept;
    void reset() noexcept { set_ = false; }
    [[nodiscard]] bool is_set() const noexcept { return set_; }

    // co_await: Status; completes at once if the event is set, else when it is set.
    [[nodiscard]] WaitAwaiter wait() noexcept { return WaitAwaiter(*this); }

private:
    detail::WaitQueue waiters_;
    bool set_;
};

// A counting semaphore with FIFO hand-off: a released permit goes to the longest-waiting task,
// and new acquirers queue behind waiting ones.
class Semaphore {
public:
    class [[nodiscard]] AcquireAwaiter {
    public:
        explicit AcquireAwaiter(Semaphore& semaphore) noexcept : semaphore_(&semaphore) {}
        [[nodiscard]] bool await_ready() const noexcept { return semaphore_->try_acquire(); }
        template <class Promise>
        bool await_suspend(std::coroutine_handle<Promise> awaiting) noexcept {
            return detail::suspend_local(waiter_, semaphore_->waiters_,
                                         detail::promise_of(awaiting), awaiting);
        }
        [[nodiscard]] Status await_resume() const noexcept { return detail::local_status(waiter_); }

    private:
        Semaphore* semaphore_;
        detail::Waiter waiter_;
    };

    explicit Semaphore(std::size_t permits) noexcept : permits_(permits) {}
    Semaphore(const Semaphore&) = delete;
    Semaphore& operator=(const Semaphore&) = delete;
    Semaphore(Semaphore&&) = delete;
    Semaphore& operator=(Semaphore&&) = delete;
    DEGITX_API ~Semaphore();

    // co_await: Status; takes one permit (waiting for one if none is free).
    [[nodiscard]] AcquireAwaiter acquire() noexcept { return AcquireAwaiter(*this); }
    // Takes a permit if one is free and no task waits.
    [[nodiscard]] DEGITX_API bool try_acquire() noexcept;
    // Returns `count` permits, waking as many waiting tasks.
    DEGITX_API void release(std::size_t count = 1) noexcept;

    [[nodiscard]] std::size_t available() const noexcept { return permits_; }

private:
    detail::WaitQueue waiters_;
    std::size_t permits_;
};

// A mutual exclusion lock for tasks, held across suspensions (e.g. while writing a message in
// several parts). FIFO hand-off: unlock() passes ownership to the longest-waiting task.
class Mutex {
public:
    // Ownership of a locked mutex; unlocks on destruction. Move-only.
    class [[nodiscard]] Guard {
    public:
        Guard() noexcept = default;
        Guard(Guard&& other) noexcept : mutex_(std::exchange(other.mutex_, nullptr)) {}
        Guard& operator=(Guard&& other) noexcept {
            if (this != &other) {
                unlock();
                mutex_ = std::exchange(other.mutex_, nullptr);
            }
            return *this;
        }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
        ~Guard() { unlock(); }

        void unlock() noexcept {
            if (mutex_ != nullptr) {
                std::exchange(mutex_, nullptr)->unlock();
            }
        }
        [[nodiscard]] bool owns_lock() const noexcept { return mutex_ != nullptr; }

    private:
        friend class Mutex;
        explicit Guard(Mutex& mutex) noexcept : mutex_(&mutex) {}

        Mutex* mutex_ = nullptr;
    };

    class [[nodiscard]] LockAwaiter {
    public:
        explicit LockAwaiter(Mutex& mutex) noexcept : mutex_(&mutex) {}
        [[nodiscard]] bool await_ready() const noexcept { return mutex_->try_take(); }
        template <class Promise>
        bool await_suspend(std::coroutine_handle<Promise> awaiting) noexcept {
            return detail::suspend_local(waiter_, mutex_->waiters_, detail::promise_of(awaiting),
                                         awaiting);
        }
        [[nodiscard]] Result<Guard> await_resume() const noexcept {
            if (waiter_.state == detail::WaitState::cancelled) {
                return Errc::cancelled;
            }
            return Guard(*mutex_);
        }

    private:
        Mutex* mutex_;
        detail::Waiter waiter_;
    };

    Mutex() noexcept = default;
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;
    Mutex(Mutex&&) = delete;
    Mutex& operator=(Mutex&&) = delete;
    // Must be unlocked, with no waiting task.
    DEGITX_API ~Mutex();

    // co_await: Result<Guard>; waits for the mutex if it is locked.
    [[nodiscard]] LockAwaiter lock() noexcept { return LockAwaiter(*this); }
    // The mutex if it is free and no task waits.
    [[nodiscard]] DEGITX_API std::optional<Guard> try_lock() noexcept;

    [[nodiscard]] bool locked() const noexcept { return locked_; }

private:
    [[nodiscard]] DEGITX_API bool try_take() noexcept;
    DEGITX_API void unlock() noexcept;

    detail::WaitQueue waiters_;
    bool locked_ = false;
};

} // namespace degitx::async
