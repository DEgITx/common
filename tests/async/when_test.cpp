// when_all and when_any.

#include <degitx/async/sleep.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/when.hpp>
#include <degitx/core/result.hpp>

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

template <class T>
Task<void> store(Task<T> task, std::optional<T>* out) {
    out->emplace(co_await std::move(task));
}

Task<Result<int>> after(Clock::Duration delay, int value) {
    DEGITX_CO_TRY(co_await sleep_for(delay));
    co_return value;
}

Task<Result<int>> fail_after(Clock::Duration delay) {
    DEGITX_CO_TRY(co_await sleep_for(delay));
    co_return Errc::not_found;
}

Task<std::string> word() {
    co_return "word";
}

Task<void> nothing() {
    co_return;
}

TEST(WhenAllTest, MixedTypesInOrder) {
    ManualLoop manual;
    auto [number, text, none] = sync_wait(manual.loop(), when_all(after(0s, 5), word(), nothing()));
    EXPECT_EQ(number, 5);
    EXPECT_EQ(text, "word");
    EXPECT_EQ(none, std::monostate{});
}

TEST(WhenAllTest, NoTasks) {
    ManualLoop manual;
    const std::tuple<> none = sync_wait(manual.loop(), when_all());
    (void)none;
}

TEST(WhenAllTest, RunsConcurrently) {
    ManualLoop manual;
    std::optional<std::tuple<Result<int>, Result<int>>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_all(after(5s, 1), after(5s, 2)), &result));
    manual.pump();
    manual.advance(5s); // both sleeps end together: 5 s in all, not 10
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(std::get<0>(*result), 1);
    EXPECT_EQ(std::get<1>(*result), 2);
}

TEST(WhenAllTest, FailureCancelsTheOthers) {
    ManualLoop manual;
    std::optional<std::tuple<Result<int>, Result<int>, Result<int>>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_all(after(1h, 1), fail_after(1s), after(2h, 3)), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value()) << "the failure ended the slow tasks early";
    EXPECT_EQ(std::get<0>(*result), Errc::cancelled);
    EXPECT_EQ(std::get<1>(*result), Errc::not_found);
    EXPECT_EQ(std::get<2>(*result), Errc::cancelled);
}

TEST(WhenAllTest, CallerCancellationReachesTheTasks) {
    ManualLoop manual;
    std::optional<std::tuple<Result<int>, Result<int>>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_all(after(1h, 1), after(1h, 2)), &result));
    manual.pump();
    scope.request_stop();
    manual.pump();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(std::get<0>(*result), Errc::cancelled);
    EXPECT_EQ(std::get<1>(*result), Errc::cancelled);
}

TEST(WhenAllTest, Vector) {
    ManualLoop manual;
    std::vector<Task<Result<int>>> tasks;
    for (int i = 0; i < 5; ++i) {
        tasks.push_back(after(std::chrono::seconds(5 - i), i));
    }
    std::optional<std::vector<Result<int>>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_all(std::move(tasks)), &result));
    manual.pump();
    manual.advance(5s);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 5U);
    for (int i = 0; i < 5; ++i) {
        EXPECT_EQ((*result)[static_cast<std::size_t>(i)], i);
    }
}

TEST(WhenAllTest, EmptyVector) {
    ManualLoop manual;
    EXPECT_TRUE(sync_wait(manual.loop(), when_all(std::vector<Task<Result<int>>>{})).empty());
    sync_wait(manual.loop(), when_all(std::vector<Task<void>>{}));
}

Task<void> mark(int* count, Clock::Duration delay) {
    (void)co_await sleep_for(delay);
    ++*count;
}

TEST(WhenAllTest, VoidVector) {
    ManualLoop manual;
    int count = 0;
    std::vector<Task<void>> tasks;
    tasks.push_back(mark(&count, 1s));
    tasks.push_back(mark(&count, 2s));
    TaskScope scope(manual.loop());
    scope.spawn(when_all(std::move(tasks)));
    manual.pump();
    manual.advance(2s);
    EXPECT_EQ(count, 2);
    EXPECT_EQ(scope.size(), 0U);
}

TEST(WhenAllTest, SynchronousTasks) {
    ManualLoop manual;
    auto [a, b] = sync_wait(manual.loop(), when_all(word(), word()));
    EXPECT_EQ(a + b, "wordword");
}

TEST(WhenAnyTest, FirstWinsAndTheOthersAreCancelled) {
    ManualLoop manual;
    std::optional<WhenAnyResult<Result<int>>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_any(after(3s, 30), after(1s, 10), after(2s, 20)), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->index, 1U);
    EXPECT_EQ(result->value, 10);
    // The losers were cancelled: their timers are gone.
    EXPECT_EQ(manual.advance(1h), 0U);
}

TEST(WhenAnyTest, Vector) {
    ManualLoop manual;
    std::vector<Task<Result<int>>> tasks;
    tasks.push_back(after(2s, 0));
    tasks.push_back(after(1s, 1));
    std::optional<WhenAnyResult<Result<int>>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_any(std::move(tasks)), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->index, 1U);
    EXPECT_EQ(result->value, 1);
}

TEST(WhenAnyTest, SynchronousWinner) {
    ManualLoop manual;
    const WhenAnyResult<std::string> result = sync_wait(manual.loop(), when_any(word(), word()));
    EXPECT_EQ(result.index, 0U);
    EXPECT_EQ(result.value, "word");
}

TEST(WhenAnyTest, VoidTasks) {
    ManualLoop manual;
    int count = 0;
    std::optional<WhenAnyResult<void>> result;
    TaskScope scope(manual.loop());
    scope.spawn(store(when_any(mark(&count, 2s), mark(&count, 1s)), &result));
    manual.pump();
    manual.advance(1s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->index, 1U);
    // The loser's sleep was cancelled, and it then counted too (it ignores the result).
    EXPECT_EQ(count, 2);
}

TEST(WhenAnyDeathTest, NeedsATask) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            ManualLoop manual;
            (void)sync_wait(manual.loop(), when_any(std::vector<Task<int>>{}));
        },
        "at least one task");
}

} // namespace
} // namespace degitx::async::test
