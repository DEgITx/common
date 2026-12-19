// EventLoop without sockets: posting, stopping, deferring, timers.

#include <degitx/async/event_loop.hpp>

#include <gtest/gtest.h>
#include <support/joining_thread.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "async/loop_fixture.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

class EventLoopTest : public LoopTest {};

INSTANTIATE_TEST_SUITE_P(Backends, EventLoopTest, ::testing::ValuesIn(backends()), backend_name);

TEST_P(EventLoopTest, BackendName) {
    auto loop = make_loop();
    ASSERT_NE(loop, nullptr);
    if (GetParam() == Backend::poll) {
        EXPECT_EQ(loop->backend_name(), "poll");
    } else {
#if defined(_WIN32)
        EXPECT_EQ(loop->backend_name(), "afd");
#elif defined(__APPLE__)
        EXPECT_EQ(loop->backend_name(), "kqueue");
#else
        EXPECT_EQ(loop->backend_name(), "epoll");
#endif
    }
}

TEST(EventLoopBackendTest, PollIsPosixOnly) {
    auto loop = EventLoop::create({.backend = Backend::poll});
#if defined(_WIN32)
    ASSERT_FALSE(loop.has_value());
    EXPECT_EQ(loop.error(), Errc::unsupported);
#else
    EXPECT_TRUE(loop.has_value());
#endif
}

TEST_P(EventLoopTest, IdleRunOnceWaitsForItsTimeout) {
    auto loop = make_loop();
    ASSERT_EQ(loop->run_once(0s), 0U);
    const auto start = std::chrono::steady_clock::now();
    ASSERT_EQ(loop->run_once(30ms), 0U);
    // Not earlier, also on Windows, whose waits may end up to a timer tick before their timeout.
    EXPECT_GE(std::chrono::steady_clock::now() - start, 30ms);
}

TEST_P(EventLoopTest, PostFromAnotherThreadWakesTheLoop) {
    auto loop = make_loop();
    bool ran = false;
    degitx::test::JoiningThread poster([&] {
        std::this_thread::sleep_for(20ms);
        loop->post([&] { ran = true; });
    });
    std::size_t total = 0;
    while (!ran) {
        Result<std::size_t> count = loop->run_once(); // no timeout: only the post can end it
        ASSERT_TRUE(count.has_value());
        total += *count;
    }
    EXPECT_EQ(total, 1U);
}

TEST_P(EventLoopTest, PostsKeepPerThreadOrder) {
    constexpr int kThreads = 4;
    constexpr int kPerThread = 2000;
    auto loop = make_loop();
    std::vector<std::vector<int>> seen(kThreads);
    std::atomic<int> finished{0};
    {
        std::vector<degitx::test::JoiningThread> threads;
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t] {
                for (int i = 0; i < kPerThread; ++i) {
                    loop->post([&, t, i] { seen[static_cast<std::size_t>(t)].push_back(i); });
                }
                loop->post([&] { finished.fetch_add(1); });
            });
        }
        while (finished.load() < kThreads) {
            ASSERT_TRUE(loop->run_once(1s).has_value());
        }
    }
    for (const std::vector<int>& values : seen) {
        ASSERT_EQ(values.size(), std::size_t{kPerThread});
        for (int i = 0; i < kPerThread; ++i) {
            ASSERT_EQ(values[static_cast<std::size_t>(i)], i);
        }
    }
}

TEST_P(EventLoopTest, StopEndsRun) {
    auto loop = make_loop();
    // From another thread.
    degitx::test::JoiningThread stopper([&] {
        std::this_thread::sleep_for(20ms);
        loop->stop();
    });
    EXPECT_TRUE(loop->run().has_value());
    stopper.join();

    // From a callback; the iteration finishes first.
    int after = 0;
    loop->post([&] {
        loop->stop();
        loop->defer([&] { ++after; });
    });
    EXPECT_TRUE(loop->run().has_value());
    EXPECT_EQ(after, 1);

    // Before run(): it returns at once, and the request is used up.
    loop->stop();
    EXPECT_TRUE(loop->run().has_value());
    EXPECT_EQ(loop->run_once(0s), 0U);
}

TEST_P(EventLoopTest, LoopMayDieAsSoonAsAPostedTaskOrStopLetsIt) {
    // Regression (TSan): post() set the wake flag and woke the poller after unlocking the queue,
    // so the loop could run the task - whose effect let the owner destroy the loop - while the
    // poster was still inside post(). The first post sets the flag, so the loop takes the queue
    // without waiting for the second post's wake-up.
    for (int round = 0; round < 300; ++round) {
        auto loop = make_loop();
        std::atomic<bool> done{false};
        degitx::test::JoiningThread poster([&] {
            loop->post([] {});
            loop->post([&] { done.store(true); });
        });
        while (!done.load()) {
            ASSERT_TRUE(loop->run_once(1s).has_value());
        }
        loop.reset();
    }
    for (int round = 0; round < 300; ++round) {
        auto loop = make_loop();
        degitx::test::JoiningThread stopper([&] { loop->stop(); });
        ASSERT_TRUE(loop->run().has_value());
        loop.reset();
    }
}

TEST_P(EventLoopTest, DeferRunsBeforeTheNextWait) {
    auto loop = make_loop();
    std::vector<std::string> order;
    loop->post([&] {
        order.emplace_back("posted");
        loop->defer([&] {
            order.emplace_back("deferred");
            loop->defer([&] { order.emplace_back("deferred again"); });
        });
    });
    EXPECT_EQ(loop->run_once(0s), 2U); // the posted task and its deferred task
    EXPECT_EQ(order, (std::vector<std::string>{"posted", "deferred"}));
    // A pending deferred task makes the wait zero, even with no timeout given.
    EXPECT_EQ(loop->run_once(), 1U);
    EXPECT_EQ(order.back(), "deferred again");
}

TEST_P(EventLoopTest, InLoopThread) {
    auto loop = make_loop();
    EXPECT_TRUE(loop->in_loop_thread()); // not running: any thread
    std::atomic<bool> inside{false};
    std::atomic<bool> other{true};
    loop->post([&] {
        inside = loop->in_loop_thread();
        degitx::test::JoiningThread([&] { other = loop->in_loop_thread(); }).join();
        loop->stop();
    });
    ASSERT_TRUE(loop->run().has_value());
    EXPECT_TRUE(inside);
    EXPECT_FALSE(other);
}

TEST_P(EventLoopTest, TimersFireInDeadlineOrder) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    std::vector<int> fired;
    Timer late = loop->add_timer(30ms, [&] { fired.push_back(30); });
    Timer early = loop->add_timer(10ms, [&] { fired.push_back(10); });
    Timer tie_first = loop->add_timer(20ms, [&] { fired.push_back(20); });
    Timer tie_second = loop->add_timer(20ms, [&] { fired.push_back(21); });
    EXPECT_TRUE(early.pending());

    EXPECT_EQ(loop->run_once(0s), 0U); // not due: a manual clock only moves when advanced
    clock.advance(20ms);
    EXPECT_EQ(loop->run_once(0s), 3U);
    EXPECT_EQ(fired, (std::vector<int>{10, 20, 21}));
    EXPECT_FALSE(early.pending());
    EXPECT_TRUE(late.pending());
    clock.advance(1h);
    EXPECT_EQ(loop->run_once(0s), 1U);
    EXPECT_EQ(fired.back(), 30);
}

TEST_P(EventLoopTest, CancelResetAndRelease) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    int count = 0;
    Timer timer = loop->add_timer(10ms, [&] { ++count; });
    timer.cancel();
    EXPECT_FALSE(timer.pending());
    clock.advance(1s);
    EXPECT_EQ(loop->run_once(0s), 0U);

    timer.reset(5ms); // the callback was kept
    EXPECT_TRUE(timer.pending());
    clock.advance(5ms);
    EXPECT_EQ(loop->run_once(0s), 1U);
    EXPECT_EQ(count, 1);

    timer.reset_at(clock.now() + 1ms);
    timer.reset(1h); // replaces the earlier schedule
    clock.advance(1ms);
    EXPECT_EQ(loop->run_once(0s), 0U);

    {
        Timer moved = std::move(timer);
        EXPECT_FALSE(timer.active()); // NOLINT(bugprone-use-after-move)
        EXPECT_TRUE(moved.pending());
    } // destroying the handle cancels it
    clock.advance(2h);
    EXPECT_EQ(loop->run_once(0s), 0U);
    EXPECT_EQ(count, 1);
}

TEST_P(EventLoopTest, DestroyingTheHandleDestroysTheCallback) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    auto token = std::make_shared<int>(0);
    std::weak_ptr<int> watch = token;
    Timer timer = loop->add_timer(1h, [token = std::move(token)] { ++*token; });
    EXPECT_FALSE(watch.expired());
    timer.release();
    EXPECT_TRUE(watch.expired()); // not kept until the deadline
    EXPECT_FALSE(timer.active());
}

TEST_P(EventLoopTest, PeriodicTimerReArmsItself) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    int ticks = 0;
    Timer timer;
    timer = loop->add_timer(10ms, [&] {
        ++ticks;
        timer.reset(10ms);
    });
    for (int i = 0; i < 5; ++i) {
        clock.advance(10ms);
        EXPECT_EQ(loop->run_once(0s), 1U);
    }
    EXPECT_EQ(ticks, 5);
    EXPECT_TRUE(timer.pending());
}

TEST_P(EventLoopTest, ZeroDelayReArmWaitsForTheNextIteration) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    int ticks = 0;
    Timer timer;
    timer = loop->add_timer(0ms, [&] {
        ++ticks;
        timer.reset(0ms); // due at once, but not in this iteration
    });
    EXPECT_EQ(loop->run_once(0s), 1U);
    EXPECT_EQ(loop->run_once(0s), 1U);
    EXPECT_EQ(ticks, 2);
}

TEST_P(EventLoopTest, TimerReleasesItselfOrAnother) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    std::optional<Timer> self;
    std::optional<Timer> victim;
    int victim_fired = 0;
    self = loop->add_timer(1ms, [&] {
        victim.reset(); // due in the same iteration, but gone
        self.reset();   // its own callback, while running: freed after it returns
    });
    victim = loop->add_timer(1ms, [&] { ++victim_fired; });
    clock.advance(1ms);
    EXPECT_EQ(loop->run_once(0s), 1U);
    EXPECT_EQ(victim_fired, 0);
    // The freed slots are reused safely.
    int fresh = 0;
    Timer a = loop->add_timer(1ms, [&] { ++fresh; });
    Timer b = loop->add_timer(1ms, [&] { ++fresh; });
    clock.advance(1ms);
    EXPECT_EQ(loop->run_once(0s), 2U);
    EXPECT_EQ(fresh, 2);
}

TEST_P(EventLoopTest, RealTimerSleepsUntilItsDeadline) {
    auto loop = make_loop();
    bool fired = false;
    const auto start = std::chrono::steady_clock::now();
    Timer timer = loop->add_timer(30ms, [&] { fired = true; });
    int iterations = 0;
    while (!fired) {
        ASSERT_TRUE(loop->run_once().has_value());
        ++iterations;
    }
    EXPECT_GE(std::chrono::steady_clock::now() - start, 30ms);
    // Waits round up and the Windows poller waits out a wait that ends early, so the loop does
    // not spin through the last partial millisecond or tick.
    EXPECT_LE(iterations, 3);
}

// What held the loop up is reported, whether it was posted, deferred or a timer.
TEST(EventLoopSlowCallbackTest, IsReportedWithHowLongItTook) {
    static std::vector<Clock::Duration> slow;
    slow.clear();
    ManualClock clock;
    auto loop = EventLoop::create({
        .clock = &clock,
        .on_slow_callback = [](Clock::Duration took) { slow.push_back(took); },
        .slow_after = 10ms,
    });
    ASSERT_TRUE(loop.has_value());
    (*loop)->post([&] { clock.advance(9ms); });
    (*loop)->post([&] { clock.advance(10ms); });
    (*loop)->defer([&] { clock.advance(20ms); });
    const Timer timer = (*loop)->add_timer(0ms, [&] { clock.advance(30ms); });
    ASSERT_EQ((*loop)->run_once(0s), 4U);
    EXPECT_EQ(slow, (std::vector<Clock::Duration>{30ms, 10ms, 20ms}));
}

TEST(IoEventsTest, CombineToWhatEitherSays) {
    constexpr IoEvents readable(IoEvents::kReadable);
    constexpr IoEvents writable(IoEvents::kWritable);
    static_assert((readable | writable) == IoEvents(IoEvents::kReadable | IoEvents::kWritable));
    static_assert((readable | IoEvents()) == readable);
    IoEvents events;
    events |= writable;
    events |= readable;
    EXPECT_TRUE(events.readable() && events.writable());
    EXPECT_FALSE(events.error() || events.hangup());
}

TEST(EventLoopDeathTest, DestroyedWithLiveHandles) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            auto loop = EventLoop::create();
            Timer timer = (*loop)->add_timer(1h, [] {});
            loop->reset();
            static_cast<void>(timer.pending());
        },
        "EventLoop destroyed with 0 watches and 1 timers still alive");
}

} // namespace
} // namespace degitx::async::test
