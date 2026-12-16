// Task<T>: laziness, results, symmetric transfer, context, yield, resume_on, sync_wait.

#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/core/result.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

std::unique_ptr<EventLoop> new_loop() {
    auto loop = EventLoop::create();
    DEGITX_CHECK(loop.has_value());
    return *std::move(loop);
}

Task<int> answer() {
    co_return 42;
}

Task<void> nothing() {
    co_return;
}

Task<int> add(int a, int b) {
    const int x = co_await answer();
    co_return x - 42 + a + b;
}

TEST(TaskTest, ReturnsValue) {
    auto loop = new_loop();
    EXPECT_EQ(sync_wait(*loop, answer()), 42);
    EXPECT_EQ(sync_wait(*loop, add(2, 3)), 5);
}

TEST(TaskTest, VoidTask) {
    auto loop = new_loop();
    sync_wait(*loop, nothing());
}

TEST(TaskTest, MoveOnlyResult) {
    auto loop = new_loop();
    auto make = []() -> Task<std::unique_ptr<std::string>> {
        co_return std::make_unique<std::string>("frame");
    };
    const std::unique_ptr<std::string> value = sync_wait(*loop, make());
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(*value, "frame");
}

// Counts its live instances: shows when a coroutine frame (which holds a copy) is destroyed.
struct Tracker {
    explicit Tracker(int* live) noexcept : live_(live) { ++*live_; }
    Tracker(const Tracker& other) noexcept : live_(other.live_) { ++*live_; }
    Tracker& operator=(const Tracker&) = delete;
    ~Tracker() { --*live_; }

    int* live_;
};

Task<int> record(Tracker tracker, int* ran) {
    (void)tracker;
    ++*ran;
    co_return 1;
}

TEST(TaskTest, IsLazyAndDestroysItsFrame) {
    int live = 0;
    int ran = 0;
    {
        Task<int> task = record(Tracker(&live), &ran);
        EXPECT_TRUE(task.valid());
        EXPECT_EQ(ran, 0) << "a task does not run until awaited";
        EXPECT_EQ(live, 1) << "the frame holds the parameter";
    }
    EXPECT_EQ(ran, 0);
    EXPECT_EQ(live, 0) << "destroying an unstarted task destroys its frame";

    auto loop = new_loop();
    {
        Task<int> task = record(Tracker(&live), &ran);
        EXPECT_EQ(sync_wait(*loop, std::move(task)), 1);
        EXPECT_FALSE(task.valid()); // NOLINT(bugprone-use-after-move): moved-from is empty
    }
    EXPECT_EQ(ran, 1);
    EXPECT_EQ(live, 0);
}

TEST(TaskTest, MoveTransfersOwnership) {
    int live = 0;
    int ran = 0;
    Task<int> a = record(Tracker(&live), &ran);
    Task<int> b = std::move(a);
    EXPECT_FALSE(a.valid()); // NOLINT(bugprone-use-after-move)
    EXPECT_TRUE(b.valid());
    Task<int> c = record(Tracker(&live), &ran);
    EXPECT_EQ(live, 2);
    c = std::move(b); // destroys c's own frame
    EXPECT_EQ(live, 1);
    auto loop = new_loop();
    EXPECT_EQ(sync_wait(*loop, std::move(c)), 1);
}

Task<Result<int>> parse_positive(int value) {
    if (value <= 0) {
        co_return Error(Errc::invalid_argument, "not positive");
    }
    co_return value;
}

Task<Result<int>> sum_positive(int a, int b) {
    DEGITX_CO_TRY_ASSIGN(const int x, co_await parse_positive(a));
    DEGITX_CO_TRY_ASSIGN(const int y, co_await parse_positive(b));
    co_return x + y;
}

TEST(TaskTest, ErrorsPropagateWithCoTry) {
    auto loop = new_loop();
    EXPECT_EQ(sync_wait(*loop, sum_positive(2, 3)), 5);
    const Result<int> failed = sync_wait(*loop, sum_positive(2, -1));
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), Errc::invalid_argument);
}

Task<int> count_up(int n) {
    int total = 0;
    for (int i = 0; i < n; ++i) {
        total += co_await answer() - 41;
    }
    co_return total;
}

TEST(TaskTest, SynchronousChainsDoNotGrowTheStack) {
    // Every awaited task completes without suspending: each returns like a call, on every
    // compiler and optimization level (no reliance on tail calls).
    auto loop = new_loop();
    EXPECT_EQ(sync_wait(*loop, count_up(1'000'000)), 1'000'000);
}

Task<int> depth(int n) {
    if (n == 0) {
        co_return 0;
    }
    co_return 1 + co_await depth(n - 1);
}

TEST(TaskTest, Recursion) {
    // Each level uses some stack, like ordinary recursion.
    auto loop = new_loop();
    EXPECT_EQ(sync_wait(*loop, depth(1'000)), 1'000);
}

Task<int> suspend_then(int value) {
    co_await yield();
    co_return value;
}

Task<int> sum_suspending(int n) {
    int total = 0;
    for (int i = 0; i < n; ++i) {
        total += co_await suspend_then(1); // completes asynchronously: symmetric transfer back
    }
    co_return total;
}

TEST(TaskTest, AsynchronousCompletionResumesTheAwaiter) {
    auto loop = new_loop();
    EXPECT_EQ(sync_wait(*loop, sum_suspending(10'000)), 10'000);
}

Task<void> check_context(EventLoop* expected_loop, StopToken expected_token, bool* ok) {
    EventLoop& loop = co_await current_loop();
    const StopToken token = co_await current_stop_token();
    *ok = &loop == expected_loop && token == expected_token;
}

Task<void> nested_context(EventLoop* expected_loop, StopToken expected_token, bool* ok) {
    co_await check_context(expected_loop, expected_token, ok); // inherited by awaited tasks
}

TEST(TaskTest, ContextIsInherited) {
    auto loop = new_loop();
    StopSource source;
    bool ok = false;
    sync_wait(*loop, nested_context(loop.get(), source.token(), &ok), source.token());
    EXPECT_TRUE(ok);
}

Task<bool> stop_seen() {
    co_return (co_await current_stop_token()).stop_requested();
}

TEST(TaskTest, SyncWaitPassesTheStopToken) {
    auto loop = new_loop();
    EXPECT_FALSE(sync_wait(*loop, stop_seen()));
    StopSource source;
    source.request_stop();
    EXPECT_TRUE(sync_wait(*loop, stop_seen(), source.token()));
}

Task<void> step_with_yield(std::vector<std::string>* log, std::string name, int steps) {
    for (int i = 0; i < steps; ++i) {
        log->push_back(name + std::to_string(i));
        co_await yield();
    }
}

Task<void> two_yielders(std::vector<std::string>* log) {
    TaskScope scope(co_await current_loop());
    scope.spawn(step_with_yield(log, "a", 3));
    scope.spawn(step_with_yield(log, "b", 3));
    co_await scope.join();
}

TEST(TaskTest, YieldInterleaves) {
    auto loop = new_loop();
    std::vector<std::string> log;
    sync_wait(*loop, two_yielders(&log));
    EXPECT_EQ(log, (std::vector<std::string>{"a0", "b0", "a1", "b1", "a2", "b2"}));
}

TEST(TaskTest, YieldLetsTheLoopIterate) {
    ManualLoop manual;
    std::vector<std::string> log;
    TaskScope scope(manual.loop());
    scope.spawn(step_with_yield(&log, "x", 3));
    // Each run_once runs the deferred continuation once: one step per iteration.
    ASSERT_TRUE(manual.loop().run_once(std::chrono::nanoseconds::zero()).has_value());
    EXPECT_EQ(log.size(), 1U);
    ASSERT_TRUE(manual.loop().run_once(std::chrono::nanoseconds::zero()).has_value());
    EXPECT_EQ(log.size(), 2U);
    manual.pump();
    EXPECT_EQ(log.size(), 3U);
    EXPECT_EQ(scope.size(), 0U);
}

// A second loop running on its own thread until stopped.
class LoopThread {
public:
    LoopThread() : loop_(new_loop()), thread_([this] { DEGITX_CHECK(loop_->run().has_value()); }) {}
    LoopThread(const LoopThread&) = delete;
    LoopThread& operator=(const LoopThread&) = delete;
    LoopThread(LoopThread&&) = delete;
    LoopThread& operator=(LoopThread&&) = delete;
    ~LoopThread() {
        loop_->stop();
        thread_.join();
    }

    [[nodiscard]] EventLoop& loop() const noexcept { return *loop_; }
    [[nodiscard]] std::thread::id id() const noexcept { return thread_.get_id(); }

private:
    std::unique_ptr<EventLoop> loop_;
    std::thread thread_;
};

struct Threads {
    std::thread::id before;
    std::thread::id away;
    std::thread::id back;
    bool away_loop_ok = false;
    bool token_hidden_away = false;
};

Task<void> hop(EventLoop* home, EventLoop* other, Threads* seen) {
    seen->before = std::this_thread::get_id();
    co_await resume_on(*other);
    seen->away = std::this_thread::get_id();
    seen->away_loop_ok = &co_await current_loop() == other;
    seen->token_hidden_away = !(co_await current_stop_token()).stop_possible();
    co_await resume_on(*home);
    seen->back = std::this_thread::get_id();
}

TEST(TaskTest, ResumeOnMovesBetweenLoops) {
    auto loop = new_loop();
    const LoopThread other;
    Threads seen;
    StopSource source;
    sync_wait(*loop, hop(loop.get(), &other.loop(), &seen), source.token());
    EXPECT_EQ(seen.before, std::this_thread::get_id());
    EXPECT_EQ(seen.away, other.id());
    EXPECT_TRUE(seen.away_loop_ok);
    EXPECT_TRUE(seen.token_hidden_away);
    EXPECT_EQ(seen.back, std::this_thread::get_id());
}

Task<std::thread::id> finish_elsewhere(EventLoop* other) {
    co_await resume_on(*other);
    co_return std::this_thread::get_id(); // the task ends on the other loop
}

Task<bool> awaiter_stays_home(EventLoop* other, std::thread::id* child_thread) {
    const std::thread::id home = std::this_thread::get_id();
    *child_thread = co_await finish_elsewhere(other);
    co_return std::this_thread::get_id() == home;
}

TEST(TaskTest, AwaiterResumesOnItsOwnLoop) {
    auto loop = new_loop();
    const LoopThread other;
    std::thread::id child_thread;
    EXPECT_TRUE(sync_wait(*loop, awaiter_stays_home(&other.loop(), &child_thread)));
    EXPECT_EQ(child_thread, other.id());
}

TEST(TaskTest, ResumeOnTheSameLoopDoesNotSuspend) {
    auto loop = new_loop();
    auto same = [](EventLoop* target) -> Task<int> {
        co_await resume_on(*target);
        co_return 7;
    };
    EXPECT_EQ(sync_wait(*loop, same(loop.get())), 7);
}

Task<void> nested_sync_wait(EventLoop* loop) {
    (void)sync_wait(*loop, answer());
    co_return;
}

TEST(TaskDeathTest, SyncWaitInsideATaskFails) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            auto loop = new_loop();
            sync_wait(*loop, nested_sync_wait(loop.get()));
        },
        "inside a callback");
}

} // namespace
} // namespace degitx::async::test
