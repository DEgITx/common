#pragma once

// Channel<T>: a bounded FIFO queue between tasks, also across loops and threads.
//
//   async::Channel<Job> jobs(64);
//   producer:  DEGITX_CO_TRY(co_await jobs.send(std::move(job)));   // waits while full
//   consumer:  while (true) {
//                  DEGITX_CO_TRY_ASSIGN(std::optional<Job> job, co_await jobs.receive());
//                  if (!job) { break; }                            // closed and drained
//                  process(*job);
//              }
//   any thread: jobs.try_send(std::move(job)); jobs.close();
//
// Senders wait while the channel holds `capacity` values; receivers wait while it is empty.
// Waiting tasks are served in FIFO order; a value goes straight to a waiting receiver.
//
// close() ends the stream: later sends fail with Errc::closed and so do the sends waiting at
// that moment (their values are dropped); receivers get the values already buffered, then
// std::nullopt. Waits are cancellable (Errc::cancelled, nothing sent or received).
//
// Thread-safety: every member may be called from any thread; tasks on different loops may share
// a channel. A task woken by another thread resumes on its own loop (a post); on the same loop
// it resumes later in the current iteration. The channel must outlive every operation on it;
// destroying it while tasks wait is a checked failure.

#include <degitx/async/detail/wait_queue.hpp>
#include <degitx/async/task.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/result.hpp>
#include <degitx/core/ring_buffer.hpp>

#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <type_traits>
#include <utility>

namespace degitx::async {

// The outcome of Channel::try_send.
enum class TrySend : std::uint8_t {
    sent,
    full,   // nothing was sent; the value is untouched
    closed, // nothing was sent; the value is untouched
};

template <class T>
class Channel {
    static_assert(std::is_nothrow_move_constructible_v<T>,
                  "Channel<T>: T must be nothrow-move-constructible");

public:
    class [[nodiscard]] SendAwaiter {
    public:
        SendAwaiter(Channel& channel, T value) noexcept
            : channel_(&channel), value_(std::move(value)) {}
        SendAwaiter(const SendAwaiter&) = delete;
        SendAwaiter& operator=(const SendAwaiter&) = delete;
        SendAwaiter(SendAwaiter&&) = delete;
        SendAwaiter& operator=(SendAwaiter&&) = delete;
        ~SendAwaiter() = default;

        // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
        [[nodiscard]] bool await_ready() const noexcept { return false; }
        template <class Promise>
        bool await_suspend(std::coroutine_handle<Promise> awaiting) {
            return channel_->suspend_send(*this, detail::promise_of(awaiting), awaiting);
        }
        [[nodiscard]] Status await_resume() noexcept {
            waiter_.stop.detach();
            switch (waiter_.state) {
            case detail::WaitState::closed:
                return Errc::closed;
            case detail::WaitState::cancelled:
                return Errc::cancelled;
            default:
                return {};
            }
        }

    private:
        friend class Channel;

        Channel* channel_;
        T value_;
        detail::Waiter waiter_;
    };

    class [[nodiscard]] ReceiveAwaiter {
    public:
        explicit ReceiveAwaiter(Channel& channel) noexcept : channel_(&channel) {}
        ReceiveAwaiter(const ReceiveAwaiter&) = delete;
        ReceiveAwaiter& operator=(const ReceiveAwaiter&) = delete;
        ReceiveAwaiter(ReceiveAwaiter&&) = delete;
        ReceiveAwaiter& operator=(ReceiveAwaiter&&) = delete;
        ~ReceiveAwaiter() = default;

        // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
        [[nodiscard]] bool await_ready() const noexcept { return false; }
        template <class Promise>
        bool await_suspend(std::coroutine_handle<Promise> awaiting) {
            return channel_->suspend_receive(*this, detail::promise_of(awaiting), awaiting);
        }
        [[nodiscard]] Result<std::optional<T>> await_resume() noexcept {
            waiter_.stop.detach();
            if (waiter_.state == detail::WaitState::cancelled) {
                return Errc::cancelled;
            }
            return std::move(value_); // nullopt: closed and drained
        }

    private:
        friend class Channel;

        Channel* channel_;
        std::optional<T> value_;
        detail::Waiter waiter_;
    };

    // Holds up to `capacity` values (at least 1, DEGITX_CHECK).
    explicit Channel(std::size_t capacity) : capacity_(capacity) {
        DEGITX_CHECK_MSG(capacity > 0, "Channel capacity must be at least 1");
    }
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    Channel(Channel&&) = delete;
    Channel& operator=(Channel&&) = delete;
    ~Channel() {
        DEGITX_CHECK_MSG(senders_.empty() && receivers_.empty(),
                         "Channel destroyed while tasks wait on it");
    }

    // co_await send(value): Status; OK once the value is in the channel (or with a receiver),
    // Errc::closed, Errc::cancelled.
    [[nodiscard]] SendAwaiter send(T value) noexcept {
        return SendAwaiter(*this, std::move(value));
    }

    // co_await receive(): Result<std::optional<T>>; the next value, std::nullopt once the
    // channel is closed and drained, Errc::cancelled.
    [[nodiscard]] ReceiveAwaiter receive() noexcept { return ReceiveAwaiter(*this); }

    // Sends without waiting. `value` is copied or moved from only if it was sent.
    template <class U = T>
        requires std::constructible_from<T, U&&>
    [[nodiscard]] TrySend try_send(U&& value) {
        detail::Waiter* woken = nullptr;
        {
            const std::lock_guard lock(mutex_);
            if (closed_) {
                return TrySend::closed;
            }
            if (Waiter* const receiver = receivers_.pop_front()) {
                hand_to_receiver(*receiver, std::forward<U>(value));
                woken = receiver;
            } else if (buffer_.size() < capacity_) {
                buffer_.emplace_back(std::forward<U>(value));
            } else {
                return TrySend::full;
            }
        }
        wake(woken);
        return TrySend::sent;
    }

    // Receives without waiting: the next value, or std::nullopt if there is none now (the
    // channel is drained when that happens after closed() returned true).
    [[nodiscard]] std::optional<T> try_receive() {
        std::optional<T> value;
        detail::Waiter* woken = nullptr;
        {
            const std::lock_guard lock(mutex_);
            if (buffer_.empty()) {
                return std::nullopt;
            }
            value.emplace(take_front(woken));
        }
        wake(woken);
        return value;
    }

    // Closes the channel (see the file comment). Later calls do nothing.
    void close() {
        detail::WaitQueue senders;
        detail::WaitQueue receivers;
        {
            const std::lock_guard lock(mutex_);
            if (closed_) {
                return;
            }
            closed_ = true;
            // Taken while locked: a cancellation that comes later finds them no longer waiting.
            while (Waiter* const sender = senders_.pop_front()) {
                sender->state = detail::WaitState::closed;
                senders.push_back(*sender);
            }
            while (Waiter* const receiver = receivers_.pop_front()) {
                receiver->state = detail::WaitState::closed;
                receivers.push_back(*receiver);
            }
        }
        wake_all(senders);
        wake_all(receivers);
    }

    [[nodiscard]] bool closed() const {
        const std::lock_guard lock(mutex_);
        return closed_;
    }
    // Values buffered now.
    [[nodiscard]] std::size_t size() const {
        const std::lock_guard lock(mutex_);
        return buffer_.size();
    }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

private:
    using Waiter = detail::Waiter;

    // Locked. Gives a value to a receiver taken from the queue.
    template <class U>
    static void hand_to_receiver(Waiter& receiver, U&& value) {
        static_cast<std::optional<T>*>(receiver.data)->emplace(std::forward<U>(value));
        receiver.state = detail::WaitState::woken;
    }

    // Locked, buffer not empty. Takes the first value; a waiting sender's value takes its
    // place, and that sender is returned in `woken`.
    T take_front(Waiter*& woken) {
        T value = std::move(buffer_.front());
        buffer_.pop_front();
        if (Waiter* const sender = senders_.pop_front()) {
            buffer_.push_back(std::move(*static_cast<T*>(sender->data)));
            sender->state = detail::WaitState::woken;
            woken = sender;
        }
        return value;
    }

    // Unlocked: resumes a waiter that was taken from a queue while locked. Its task stays
    // suspended until this resume, so the waiter is still alive.
    static void wake(Waiter* waiter) {
        if (waiter != nullptr) {
            detail::schedule_resume(*waiter->loop, waiter->handle);
        }
    }

    static void wake_all(detail::WaitQueue& queue) {
        while (Waiter* const waiter = queue.pop_front()) {
            wake(waiter);
        }
    }

    // Registers the cancellation of a queued waiter. Called unlocked: a cancellation that is
    // already requested runs the callback at once, and it takes the lock. Another thread may
    // have woken the waiter meanwhile; its resume runs on this thread, after this returns.
    void watch_cancellation(Waiter& waiter, StopToken token) noexcept {
        waiter.stop.attach(
            token,
            [](void* context) noexcept {
                auto& self = *static_cast<Waiter*>(context);
                // Runs on the waiter's loop thread, inside request_stop().
                auto* const channel = static_cast<Channel*>(self.owner);
                {
                    const std::lock_guard lock(channel->mutex_);
                    if (self.state != detail::WaitState::waiting) {
                        return; // already woken or closed: that resume is on its way
                    }
                    self.queue->remove(self);
                    self.state = detail::WaitState::cancelled;
                }
                self.loop->defer([handle = self.handle] { handle.resume(); });
            },
            &waiter);
    }

    bool suspend_send(SendAwaiter& awaiter, const detail::PromiseBase& promise,
                      std::coroutine_handle<> awaiting) {
        Waiter& waiter = awaiter.waiter_;
        const StopToken token = promise.stop_token();
        Waiter* woken = nullptr;
        {
            const std::lock_guard lock(mutex_);
            if (closed_) {
                waiter.state = detail::WaitState::closed;
                return false;
            }
            if (Waiter* const receiver = receivers_.pop_front()) {
                hand_to_receiver(*receiver, std::move(awaiter.value_));
                woken = receiver;
                waiter.state = detail::WaitState::woken;
            } else if (buffer_.size() < capacity_) {
                buffer_.push_back(std::move(awaiter.value_));
                waiter.state = detail::WaitState::woken;
            } else if (token.stop_requested()) {
                waiter.state = detail::WaitState::cancelled;
                return false;
            } else {
                enqueue(waiter, senders_, &awaiter.value_, promise, awaiting);
                woken = &waiter; // marks "suspended": its state is not ours to read once unlocked
            }
        }
        if (woken != &waiter) {
            wake(woken);
            return false;
        }
        watch_cancellation(waiter, token);
        return true;
    }

    bool suspend_receive(ReceiveAwaiter& awaiter, const detail::PromiseBase& promise,
                         std::coroutine_handle<> awaiting) {
        Waiter& waiter = awaiter.waiter_;
        const StopToken token = promise.stop_token();
        Waiter* woken = nullptr;
        {
            const std::lock_guard lock(mutex_);
            if (!buffer_.empty()) {
                awaiter.value_.emplace(take_front(woken));
                waiter.state = detail::WaitState::woken;
            } else if (closed_) {
                waiter.state = detail::WaitState::closed;
                return false;
            } else if (token.stop_requested()) {
                waiter.state = detail::WaitState::cancelled;
                return false;
            } else {
                enqueue(waiter, receivers_, &awaiter.value_, promise, awaiting);
                woken = &waiter; // marks "suspended", as in suspend_send
            }
        }
        if (woken != &waiter) {
            wake(woken);
            return false;
        }
        watch_cancellation(waiter, token);
        return true;
    }

    // Locked.
    void enqueue(Waiter& waiter, detail::WaitQueue& queue, void* data,
                 const detail::PromiseBase& promise, std::coroutine_handle<> awaiting) noexcept {
        waiter.handle = awaiting;
        waiter.loop = &promise.loop();
        waiter.data = data;
        waiter.owner = this;
        waiter.state = detail::WaitState::waiting;
        queue.push_back(waiter);
    }

    mutable std::mutex mutex_;
    RingBuffer<T> buffer_;
    detail::WaitQueue senders_;   // wait while the buffer is full
    detail::WaitQueue receivers_; // wait while the buffer is empty
    std::size_t capacity_;
    bool closed_ = false;
};

} // namespace degitx::async
