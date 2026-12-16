// TaskScope: spawning, joining, cancellation, frame lifetime.

#include <degitx/async/sleep.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

Task<void> append(std::vector<int>* log, int value) {
    log->push_back(value);
    co_return;
}

Task<void> sleep_then_append(std::vector<int>* log, int value, Clock::Duration delay) {
    if ((co_await sleep_for(delay)).has_value()) {
        log->push_back(value);
    } else {
        log->push_back(-value);
    }
}

TEST(TaskScopeTest, SpawnedTasksStartLaterAndJoin) {
    ManualLoop manual;
    std::vector<int> log;
    TaskScope scope(manual.loop());
    scope.spawn(append(&log, 1));
    scope.spawn(append(&log, 2));
    EXPECT_TRUE(log.empty()) << "spawn does not run the task inline";
    EXPECT_EQ(scope.size(), 2U);
    manual.pump();
    EXPECT_EQ(log, (std::vector<int>{1, 2}));
    EXPECT_EQ(scope.size(), 0U);
}

Task<void> spawn_and_join(std::vector<int>* log, bool* joined) {
    TaskScope scope(co_await current_loop());
    scope.spawn(sleep_then_append(log, 3, 30ms));
    scope.spawn(sleep_then_append(log, 1, 10ms));
    scope.spawn(sleep_then_append(log, 2, 20ms));
    co_await scope.join();
    *joined = true;
}

TEST(TaskScopeTest, JoinWaitsForEveryTask) {
    ManualLoop manual;
    std::vector<int> log;
    bool joined = false;
    TaskScope root(manual.loop());
    root.spawn(spawn_and_join(&log, &joined));
    manual.pump();
    manual.advance(10ms);
    manual.advance(10ms);
    EXPECT_EQ(log, (std::vector<int>{1, 2}));
    EXPECT_FALSE(joined);
    manual.advance(10ms);
    EXPECT_EQ(log, (std::vector<int>{1, 2, 3}));
    EXPECT_TRUE(joined);
}

Task<void> join_empty(bool* joined) {
    TaskScope scope(co_await current_loop());
    co_await scope.join();
    *joined = true;
}

TEST(TaskScopeTest, JoiningAnEmptyScopeDoesNotWait) {
    ManualLoop manual;
    bool joined = false;
    sync_wait(manual.loop(), join_empty(&joined));
    EXPECT_TRUE(joined);
}

Task<void> spawn_more(TaskScope* scope, std::vector<int>* log, int depth) {
    log->push_back(depth);
    if (depth > 0) {
        scope->spawn(spawn_more(scope, log, depth - 1));
    }
    co_return;
}

Task<void> join_growing(std::vector<int>* log) {
    TaskScope scope(co_await current_loop());
    scope.spawn(spawn_more(&scope, log, 3));
    co_await scope.join(); // also waits for tasks spawned while it waits
    log->push_back(100);
}

TEST(TaskScopeTest, JoinIncludesTasksSpawnedWhileWaiting) {
    ManualLoop manual;
    std::vector<int> log;
    sync_wait(manual.loop(), join_growing(&log));
    EXPECT_EQ(log, (std::vector<int>{3, 2, 1, 0, 100}));
}

TEST(TaskScopeTest, RequestStopCancelsTasks) {
    ManualLoop manual;
    std::vector<int> log;
    TaskScope scope(manual.loop());
    scope.spawn(sleep_then_append(&log, 1, 1h));
    scope.spawn(sleep_then_append(&log, 2, 1h));
    manual.pump();
    EXPECT_TRUE(log.empty());
    EXPECT_TRUE(scope.request_stop());
    EXPECT_FALSE(scope.request_stop());
    EXPECT_TRUE(scope.stop_requested());
    manual.pump(); // no time passes: the sleeps end because of the request
    EXPECT_EQ(log.size(), 2U);
    EXPECT_EQ(log[0] + log[1], -3);
    EXPECT_EQ(scope.size(), 0U);
}

TEST(TaskScopeTest, TasksSpawnedAfterStopStartCancelled) {
    ManualLoop manual;
    std::vector<int> log;
    TaskScope scope(manual.loop());
    scope.request_stop();
    scope.spawn(sleep_then_append(&log, 5, 1h));
    manual.pump();
    EXPECT_EQ(log, (std::vector<int>{-5}));
}

TEST(TaskScopeTest, ParentTokenCancelsTheScope) {
    ManualLoop manual;
    std::vector<int> log;
    StopSource parent;
    TaskScope scope(manual.loop(), parent.token());
    scope.spawn(sleep_then_append(&log, 7, 1h));
    manual.pump();
    parent.request_stop();
    EXPECT_TRUE(scope.stop_requested());
    manual.pump();
    EXPECT_EQ(log, (std::vector<int>{-7}));
}

TEST(TaskScopeTest, ScopeCreatedUnderAStoppedParentIsStopped) {
    ManualLoop manual;
    StopSource parent;
    parent.request_stop();
    const TaskScope scope(manual.loop(), parent.token());
    EXPECT_TRUE(scope.stop_requested());
}

struct Tracker {
    explicit Tracker(int* live) noexcept : live_(live) { ++*live_; }
    Tracker(const Tracker& other) noexcept : live_(other.live_) { ++*live_; }
    Tracker& operator=(const Tracker&) = delete;
    ~Tracker() { --*live_; }

    int* live_;
};

Task<void> hold(Tracker tracker, Clock::Duration delay) {
    (void)tracker;
    (void)co_await sleep_for(delay);
}

TEST(TaskScopeTest, FramesAreDestroyedWhenTasksFinish) {
    ManualLoop manual;
    int live = 0;
    TaskScope scope(manual.loop());
    scope.spawn(hold(Tracker(&live), 10ms));
    scope.spawn(hold(Tracker(&live), 20ms));
    EXPECT_EQ(live, 2);
    manual.pump();
    manual.advance(10ms);
    EXPECT_EQ(live, 1);
    manual.advance(10ms);
    EXPECT_EQ(live, 0);
}

TEST(TaskScopeTest, ScopeIsReusableAfterJoin) {
    ManualLoop manual;
    std::vector<int> log;
    TaskScope scope(manual.loop());
    scope.spawn(append(&log, 1));
    manual.pump();
    scope.spawn(append(&log, 2));
    manual.pump();
    EXPECT_EQ(log, (std::vector<int>{1, 2}));
}

TEST(TaskScopeDeathTest, DestroyingAScopeWithRunningTasksFails) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            ManualLoop manual;
            std::vector<int> log;
            TaskScope scope(manual.loop());
            scope.spawn(sleep_then_append(&log, 1, 1h));
            manual.pump();
        },
        "still running");
}

Task<void> join_twice(TaskScope* scope) {
    co_await scope->join();
}

TEST(TaskScopeDeathTest, TwoJoinersFail) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            ManualLoop manual;
            std::vector<int> log;
            TaskScope scope(manual.loop());
            scope.spawn(sleep_then_append(&log, 1, 1h));
            TaskScope joiners(manual.loop());
            joiners.spawn(join_twice(&scope));
            joiners.spawn(join_twice(&scope));
            manual.pump();
        },
        "two tasks at once");
}

} // namespace
} // namespace degitx::async::test
