// sleep_for / sleep_until and with_timeout / with_deadline, on a ManualClock.

#include <degitx/async/sleep.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/core/result.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <optional>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

// Runs `task` in a scope on the manual loop and stores its result when it finishes.
template <class T>
Task<void> store(Task<T> task, std::optional<T>* out) {
    out->emplace(co_await std::move(task));
}

Task<Status> sleep_status(Clock::Duration delay) {
    co_return co_await sleep_for(delay);
}

TEST(SleepTest, CompletesWhenTheTimeHasCome) {
    ManualLoop manual;
    std::optional<Status> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(sleep_status(5s), &result));
    manual.pump();
    manual.advance(4s);
    EXPECT_FALSE(result.has_value());
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->has_value());
}

TEST(SleepTest, ZeroDelayWaitsForTheNextIteration) {
    ManualLoop manual;
    std::optional<Status> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(sleep_status(0s), &result));
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->has_value());
}

Task<Status> sleep_until_status(Clock::TimePoint deadline) {
    co_return co_await sleep_until(deadline);
}

TEST(SleepTest, SleepUntil) {
    ManualLoop manual;
    std::optional<Status> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(sleep_until_status(manual.clock().now() + 3s), &result));
    manual.pump();
    manual.advance(2s);
    EXPECT_FALSE(result.has_value());
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->has_value());
}

TEST(SleepTest, CancellationEndsTheSleep) {
    ManualLoop manual;
    std::optional<Status> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(sleep_status(1h), &result));
    manual.pump();
    scope.request_stop();
    EXPECT_FALSE(result.has_value()) << "the task resumes in a later step, not inside the request";
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::cancelled);
    // The cancelled timer is gone: advancing past it runs nothing.
    EXPECT_EQ(manual.advance(2h), 0U);
}

TEST(SleepTest, AlreadyCancelledDoesNotSleep) {
    ManualLoop manual;
    std::optional<Status> result;
    TaskScope scope(manual.loop());
    scope.request_stop();
    scope.spawn(store(sleep_status(1h), &result));
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::cancelled);
}

// Sleeps for `delay`, then returns `value`; a cancelled sleep returns its error.
Task<Result<int>> slow_value(Clock::Duration delay, int value) {
    DEGITX_CO_TRY(co_await sleep_for(delay));
    co_return value;
}

// Like slow_value, but ignores cancellation: returns its value however the sleep ended.
Task<Result<int>> stubborn_value(Clock::Duration delay, int value) {
    (void)co_await sleep_for(delay);
    co_return value;
}

TEST(TimeoutTest, InTime) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(slow_value(1s, 7), 5s), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 7);
    // The timeout's timer was released with the operation.
    EXPECT_EQ(manual.advance(10s), 0U);
}

TEST(TimeoutTest, TooSlowTimesOut) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(slow_value(10s, 7), 2s), &result));
    manual.pump();
    manual.advance(1s);
    EXPECT_FALSE(result.has_value());
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::timed_out);
}

TEST(TimeoutTest, ResultDespiteExpiryIsKept) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(stubborn_value(10s, 9), 1s), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, 9);
}

TEST(TimeoutTest, CallerCancellationIsReportedAsCancelled) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(slow_value(10s, 7), 5s), &result));
    manual.pump();
    scope.request_stop();
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::cancelled);
}

TEST(TimeoutTest, AlreadyCancelledCaller) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.request_stop();
    scope.spawn(store(with_timeout(slow_value(10s, 7), 5s), &result));
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::cancelled);
}

Task<Result<int>> immediate(int value) {
    co_return value;
}

TEST(TimeoutTest, SynchronousTask) {
    ManualLoop manual;
    EXPECT_EQ(sync_wait(manual.loop(), with_timeout(immediate(3), 1s)), 3);
    EXPECT_EQ(manual.advance(2s), 0U);
}

TEST(TimeoutTest, StatusTasks) {
    ManualLoop manual;
    std::optional<Status> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(sleep_status(10s), 1s), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::timed_out);
}

TEST(TimeoutTest, Deadline) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_deadline(slow_value(10s, 7), manual.clock().now() + 3s), &result));
    manual.pump();
    manual.advance(2s);
    EXPECT_FALSE(result.has_value());
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::timed_out);
}

TEST(TimeoutTest, PastDeadlineTimesOutAtOnce) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_deadline(slow_value(10s, 7), manual.clock().now() - 1s), &result));
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::timed_out);
}

Task<Result<int>> nested_timeouts() {
    // The inner limit is longer than the outer one: the outer expires first, and the inner
    // operation sees a cancellation (not its own timeout).
    co_return co_await with_timeout(with_timeout(slow_value(10s, 1), 5s), 2s);
}

TEST(TimeoutTest, NestedTimeouts) {
    ManualLoop manual;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(nested_timeouts(), &result));
    manual.pump();
    manual.advance(2s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::timed_out);
}

TEST(TimeoutTest, ExtraTokenCancelsOnlyThatOperation) {
    ManualLoop manual;
    StopSource also;
    std::optional<Result<int>> cut;
    std::optional<Result<int>> other;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(slow_value(10s, 7), 5s, also.token()), &cut));
    scope.spawn(store(with_timeout(slow_value(1s, 8), 5s), &other));
    manual.pump();
    also.request_stop();
    manual.pump();
    ASSERT_TRUE(cut.has_value());
    EXPECT_EQ(*cut, Errc::cancelled);
    EXPECT_FALSE(other.has_value());
    EXPECT_FALSE(scope.stop_requested());
    manual.advance(1s);
    ASSERT_TRUE(other.has_value());
    EXPECT_EQ(*other, 8);
}

TEST(TimeoutTest, ExtraTokenAlreadyStopped) {
    ManualLoop manual;
    StopSource also;
    also.request_stop();
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(
        with_deadline(slow_value(1s, 7), manual.loop().clock().now() + 5s, also.token()), &result));
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::cancelled);
}

TEST(TimeoutTest, ExtraTokenStillTimesOut) {
    ManualLoop manual;
    StopSource also;
    std::optional<Result<int>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(with_timeout(slow_value(10s, 7), 2s, also.token()), &result));
    manual.pump();
    manual.advance(2s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, Errc::timed_out);
}

} // namespace
} // namespace degitx::async::test
