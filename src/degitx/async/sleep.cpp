#include <degitx/async/sleep.hpp>

namespace degitx::async::detail {

bool SleepAwaiter::start(const PromiseBase& promise, std::coroutine_handle<> awaiting) {
    const StopToken token = promise.stop_token();
    if (token.stop_requested()) {
        status_ = Errc::cancelled;
        return false;
    }
    handle_ = awaiting;
    loop_ = &promise.loop();
    const Clock::TimePoint deadline = relative_ ? loop_->clock().now() + delay_ : deadline_;
    timer_ = loop_->add_timer_at(deadline, [this] {
        stop_.detach();
        handle_.resume(); // from the timer callback: the loop allows the task to drop the timer
    });
    stop_.attach(
        token,
        [](void* context) noexcept {
            auto& self = *static_cast<SleepAwaiter*>(context);
            self.timer_.cancel();
            self.status_ = Errc::cancelled;
            self.loop_->defer([handle = self.handle_] { handle.resume(); });
        },
        this);
    return true;
}

} // namespace degitx::async::detail
