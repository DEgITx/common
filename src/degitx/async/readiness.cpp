#include <degitx/async/readiness.hpp>
#include <degitx/core/assert.hpp>

#include <cstdint>
#include <utility>

namespace degitx::async {
namespace {

[[nodiscard]] Interest without(Interest interest, Interest removed) noexcept {
    return static_cast<Interest>(static_cast<unsigned>(interest) & ~static_cast<unsigned>(removed) &
                                 3U);
}

} // namespace

struct Readiness::State {
    EventLoop* loop = nullptr;
    Watch watch;
    Interest armed = Interest::none; // what the watch is registered for
    WaitAwaiter* reader = nullptr;
    WaitAwaiter* writer = nullptr;

    [[nodiscard]] WaitAwaiter*& slot(Interest direction) noexcept {
        return direction == Interest::read ? reader : writer;
    }

    void on_events(IoEvents events) {
        const bool failure = events.error() || events.hangup();
        const bool read_ready = events.readable() || failure;
        const bool write_ready = events.writable() || failure;
        WaitAwaiter* const woken_reader = read_ready ? std::exchange(reader, nullptr) : nullptr;
        WaitAwaiter* const woken_writer = write_ready ? std::exchange(writer, nullptr) : nullptr;

        // A direction reported with nobody waiting is dropped now; a direction whose waiter is
        // woken stays registered for that task's next wait.
        Interest wanted = armed;
        if (read_ready && woken_reader == nullptr) {
            wanted = without(wanted, Interest::read);
        }
        if (write_ready && woken_writer == nullptr) {
            wanted = without(wanted, Interest::write);
        }
        // If the OS refuses, the registration stays as it was and the next report retries.
        if (wanted != armed && watch.set_interest(wanted).has_value()) {
            armed = wanted;
        }

        // Nothing of the state is used after the first resume: that task may destroy it.
        for (WaitAwaiter* const awaiter : {woken_reader, woken_writer}) {
            if (awaiter != nullptr) {
                awaiter->stop_.detach();
                awaiter->events_ = events;
                awaiter->handle_.resume();
            }
        }
    }
};

Readiness::Readiness() noexcept = default;
Readiness::Readiness(Readiness&& other) noexcept = default;

Readiness& Readiness::operator=(Readiness&& other) noexcept {
    if (this != &other) {
        reset();
        state_ = std::move(other.state_);
    }
    return *this;
}

Readiness::~Readiness() {
    reset();
}

Readiness::Readiness(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {}

Result<Readiness> Readiness::create(EventLoop& loop, SocketHandle socket) {
    auto state = std::make_unique<State>();
    state->loop = &loop;
    State* const raw = state.get();
    DEGITX_TRY_ASSIGN(state->watch, loop.watch(socket, Interest::none,
                                               [raw](IoEvents events) { raw->on_events(events); }));
    return Readiness(std::move(state));
}

Readiness::WaitAwaiter Readiness::wait(Interest direction) noexcept {
    DEGITX_ASSERT_MSG(state_ != nullptr, "wait on an inactive Readiness");
    DEGITX_ASSERT_MSG(direction == Interest::read || direction == Interest::write,
                      "Readiness waits for read or write, one at a time");
    return {state_.get(), direction};
}

void Readiness::reset() noexcept {
    if (state_ == nullptr) {
        return;
    }
    DEGITX_CHECK_MSG(state_->reader == nullptr && state_->writer == nullptr,
                     "Readiness destroyed while a task waits on it");
    state_.reset();
}

SocketHandle Readiness::socket() const noexcept {
    return state_ != nullptr ? state_->watch.socket() : kInvalidSocket;
}

bool Readiness::WaitAwaiter::begin_wait(const detail::PromiseBase& promise,
                                        std::coroutine_handle<> awaiting) {
    DEGITX_ASSERT_MSG(&promise.loop() == state_->loop, "Readiness awaited from another loop");
    WaitAwaiter*& slot = state_->slot(direction_);
    DEGITX_CHECK_MSG(slot == nullptr, "two tasks wait for the same direction of a socket");
    const StopToken token = promise.stop_token();
    if (token.stop_requested()) {
        status_ = Errc::cancelled;
        return false;
    }
    if (!has(state_->armed, direction_)) {
        const Interest wanted = state_->armed | direction_;
        status_ = state_->watch.set_interest(wanted);
        if (!status_) {
            return false;
        }
        state_->armed = wanted;
    }
    slot = this;
    handle_ = awaiting;
    loop_ = &promise.loop();
    stop_.attach(
        token,
        [](void* context) noexcept {
            auto& self = *static_cast<WaitAwaiter*>(context);
            self.state_->slot(self.direction_) = nullptr;
            self.status_ = Errc::cancelled;
            self.loop_->defer([handle = self.handle_] { handle.resume(); });
        },
        this);
    return true;
}

Result<IoEvents> Readiness::WaitAwaiter::await_resume() noexcept {
    if (!status_) {
        return status_.error();
    }
    return events_;
}

} // namespace degitx::async
