#pragma once

// Helpers for coroutine tests: a loop on a ManualClock and a way to run it without waiting.
//
// Coroutine lambdas in tests take what they use as parameters, never as captures: a lambda
// object is gone by the time the lazy task runs, and with it its captures.

#include <degitx/async/clock.hpp>
#include <degitx/async/event_loop.hpp>
#include <degitx/core/assert.hpp>

#include <chrono>
#include <cstddef>
#include <memory>

namespace degitx::async::test {

// Runs iterations without waiting until one runs nothing; returns the callbacks and tasks run.
inline std::size_t pump(EventLoop& loop) {
    std::size_t total = 0;
    while (true) {
        const Result<std::size_t> ran = loop.run_once(std::chrono::nanoseconds::zero());
        DEGITX_CHECK(ran.has_value());
        if (*ran == 0) {
            return total;
        }
        total += *ran;
    }
}

// Runs iterations (waiting up to 10 ms each) until `done` is true or 10 s have passed; returns
// `done`. For tests with real sockets and threads.
inline bool run_until(EventLoop& loop, const bool& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!done && std::chrono::steady_clock::now() < deadline) {
        DEGITX_CHECK(loop.run_once(std::chrono::milliseconds(10)).has_value());
    }
    return done;
}

// A loop whose timers follow a ManualClock: advance() moves time and runs what became due.
class ManualLoop {
public:
    ManualLoop() {
        Result<std::unique_ptr<EventLoop>> created = EventLoop::create({.clock = &clock_});
        DEGITX_CHECK(created.has_value());
        loop_ = *std::move(created);
    }

    [[nodiscard]] EventLoop& loop() const noexcept { return *loop_; }
    [[nodiscard]] ManualClock& clock() noexcept { return clock_; }

    std::size_t pump() { return test::pump(*loop_); }
    std::size_t advance(Clock::Duration delta) {
        clock_.advance(delta);
        return pump();
    }

private:
    ManualClock clock_;
    std::unique_ptr<EventLoop> loop_;
};

} // namespace degitx::async::test
