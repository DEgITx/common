#include <degitx/async/sync.hpp>
#include <degitx/core/assert.hpp>

namespace degitx::async::detail {

bool suspend_local(Waiter& waiter, WaitQueue& queue, const PromiseBase& promise,
                   std::coroutine_handle<> awaiting) noexcept {
    const StopToken token = promise.stop_token();
    if (token.stop_requested()) {
        waiter.state = WaitState::cancelled;
        return false;
    }
    waiter.handle = awaiting;
    waiter.loop = &promise.loop();
    waiter.state = WaitState::waiting;
    queue.push_back(waiter);
    waiter.stop.attach(
        token,
        [](void* context) noexcept {
            auto& self = *static_cast<Waiter*>(context);
            self.queue->remove(self);
            self.state = WaitState::cancelled;
            // Deferred: request_stop() is still running its callbacks.
            self.loop->defer([handle = self.handle] { handle.resume(); });
        },
        &waiter);
    return true;
}

void wake_local(Waiter& waiter) noexcept {
    waiter.stop.detach();
    waiter.state = WaitState::woken;
    waiter.loop->defer([handle = waiter.handle] { handle.resume(); });
}

} // namespace degitx::async::detail

namespace degitx::async {

Event::~Event() {
    DEGITX_CHECK_MSG(waiters_.empty(), "Event destroyed while tasks wait on it");
}

void Event::set() noexcept {
    set_ = true;
    while (detail::Waiter* const waiter = waiters_.pop_front()) {
        detail::wake_local(*waiter);
    }
}

Semaphore::~Semaphore() {
    DEGITX_CHECK_MSG(waiters_.empty(), "Semaphore destroyed while tasks wait on it");
}

bool Semaphore::try_acquire() noexcept {
    if (permits_ == 0 || !waiters_.empty()) {
        return false;
    }
    --permits_;
    return true;
}

void Semaphore::release(std::size_t count) noexcept {
    permits_ += count;
    while (permits_ > 0) {
        detail::Waiter* const waiter = waiters_.pop_front();
        if (waiter == nullptr) {
            break;
        }
        --permits_;
        detail::wake_local(*waiter);
    }
}

Mutex::~Mutex() {
    DEGITX_CHECK_MSG(!locked_ && waiters_.empty(), "Mutex destroyed while locked");
}

std::optional<Mutex::Guard> Mutex::try_lock() noexcept {
    if (!try_take()) {
        return std::nullopt;
    }
    return Guard(*this);
}

bool Mutex::try_take() noexcept {
    if (locked_ || !waiters_.empty()) {
        return false;
    }
    locked_ = true;
    return true;
}

void Mutex::unlock() noexcept {
    DEGITX_ASSERT(locked_);
    if (detail::Waiter* const waiter = waiters_.pop_front()) {
        // Ownership passes to the waiter: the mutex stays locked.
        detail::wake_local(*waiter);
        return;
    }
    locked_ = false;
}

} // namespace degitx::async
