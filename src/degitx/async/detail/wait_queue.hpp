#pragma once

// Suspended tasks waiting for a synchronization primitive or a channel: an intrusive FIFO of
// waiters that live in the awaiting coroutines' frames, so waiting allocates nothing.

#include <degitx/async/event_loop.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/core/assert.hpp>

#include <coroutine>
#include <cstdint>
#include <utility>

namespace degitx::async::detail {

class WaitQueue;

enum class WaitState : std::uint8_t {
    idle,      // not waiting (yet)
    waiting,   // in a queue
    woken,     // taken from the queue by the primitive: got what it waited for
    closed,    // taken from the queue by Channel::close()
    cancelled, // removed by its cancellation, or cancelled before it waited
};

// One suspended task. The primitives keep it in a WaitQueue until they wake it or its
// cancellation removes it.
struct Waiter {
    Waiter() noexcept = default;
    Waiter(const Waiter&) = delete;
    Waiter& operator=(const Waiter&) = delete;
    Waiter(Waiter&&) = delete;
    Waiter& operator=(Waiter&&) = delete;
    ~Waiter() = default;

    std::coroutine_handle<> handle;
    EventLoop* loop = nullptr; // where the task resumes
    WaitQueue* queue = nullptr;
    Waiter* prev = nullptr;
    Waiter* next = nullptr;
    StopRegistration stop;
    void* data = nullptr;  // what the primitive hands over (channels: the value)
    void* owner = nullptr; // the primitive, for cancellation callbacks that need it
    WaitState state = WaitState::idle;
};

class WaitQueue {
public:
    WaitQueue() noexcept = default;
    WaitQueue(const WaitQueue&) = delete;
    WaitQueue& operator=(const WaitQueue&) = delete;
    WaitQueue(WaitQueue&& other) noexcept
        : head_(std::exchange(other.head_, nullptr)), tail_(std::exchange(other.tail_, nullptr)) {
        for (Waiter* waiter = head_; waiter != nullptr; waiter = waiter->next) {
            waiter->queue = this;
        }
    }
    WaitQueue& operator=(WaitQueue&&) = delete;
    ~WaitQueue() = default;

    [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }

    void push_back(Waiter& waiter) noexcept {
        DEGITX_ASSERT(waiter.queue == nullptr);
        waiter.queue = this;
        waiter.prev = tail_;
        waiter.next = nullptr;
        if (tail_ != nullptr) {
            tail_->next = &waiter;
        } else {
            head_ = &waiter;
        }
        tail_ = &waiter;
    }

    // The first waiter, unlinked; nullptr if empty.
    [[nodiscard]] Waiter* pop_front() noexcept {
        Waiter* const waiter = head_;
        if (waiter != nullptr) {
            remove(*waiter);
        }
        return waiter;
    }

    void remove(Waiter& waiter) noexcept {
        DEGITX_ASSERT(waiter.queue == this);
        if (waiter.prev != nullptr) {
            waiter.prev->next = waiter.next;
        } else {
            head_ = waiter.next;
        }
        if (waiter.next != nullptr) {
            waiter.next->prev = waiter.prev;
        } else {
            tail_ = waiter.prev;
        }
        waiter.queue = nullptr;
        waiter.prev = nullptr;
        waiter.next = nullptr;
    }

private:
    Waiter* head_ = nullptr;
    Waiter* tail_ = nullptr;
};

// Resumes `handle` on `loop`: deferred (no system call) when called on that loop's thread,
// posted otherwise. Never inline: the caller's state may be in flux.
inline void schedule_resume(EventLoop& loop, std::coroutine_handle<> handle) {
    if (EventLoop::current() == &loop) {
        loop.defer([handle] { handle.resume(); });
    } else {
        loop.post([handle] { handle.resume(); });
    }
}

} // namespace degitx::async::detail
