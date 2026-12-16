// Event, Semaphore, Mutex.

#include <degitx/async/sleep.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

using namespace std::chrono_literals;

Task<void> wait_event(Event* event, std::vector<std::string>* log, std::string name) {
    const Status status = co_await event->wait();
    log->push_back(name + (status.has_value() ? "" : ":cancelled"));
}

TEST(EventTest, SetReleasesEveryWaiterInOrder) {
    ManualLoop manual;
    Event event;
    std::vector<std::string> log;
    TaskScope scope(manual.loop());
    scope.spawn(wait_event(&event, &log, "a"));
    scope.spawn(wait_event(&event, &log, "b"));
    manual.pump();
    EXPECT_TRUE(log.empty());
    EXPECT_FALSE(event.is_set());
    event.set();
    EXPECT_TRUE(log.empty()) << "waiters resume later, not inside set()";
    manual.pump();
    EXPECT_EQ(log, (std::vector<std::string>{"a", "b"}));
}

TEST(EventTest, SetEventDoesNotWaitUntilReset) {
    ManualLoop manual;
    Event event(true);
    std::vector<std::string> log;
    TaskScope scope(manual.loop());
    scope.spawn(wait_event(&event, &log, "a"));
    manual.pump();
    EXPECT_EQ(log, (std::vector<std::string>{"a"}));
    event.reset();
    scope.spawn(wait_event(&event, &log, "b"));
    manual.pump();
    EXPECT_EQ(log.size(), 1U);
    event.set();
    manual.pump();
    EXPECT_EQ(log, (std::vector<std::string>{"a", "b"}));
}

TEST(EventTest, CancelledWaiterLeaves) {
    ManualLoop manual;
    Event event;
    std::vector<std::string> log;
    TaskScope cancelled(manual.loop());
    TaskScope kept(manual.loop());
    cancelled.spawn(wait_event(&event, &log, "a"));
    kept.spawn(wait_event(&event, &log, "b"));
    manual.pump();
    cancelled.request_stop();
    manual.pump();
    EXPECT_EQ(log, (std::vector<std::string>{"a:cancelled"}));
    event.set();
    manual.pump();
    EXPECT_EQ(log, (std::vector<std::string>{"a:cancelled", "b"}));
}

TEST(EventTest, AlreadyCancelledWaitFails) {
    ManualLoop manual;
    Event event;
    std::vector<std::string> log;
    TaskScope scope(manual.loop());
    scope.request_stop();
    scope.spawn(wait_event(&event, &log, "a"));
    manual.pump();
    EXPECT_EQ(log, (std::vector<std::string>{"a:cancelled"}));
}

struct Gauge {
    int now = 0;
    int peak = 0;
};

Task<void> use_slot(Semaphore* semaphore, Gauge* gauge, std::vector<int>* order, int id) {
    if (!(co_await semaphore->acquire()).has_value()) {
        order->push_back(-id);
        co_return;
    }
    order->push_back(id);
    gauge->peak = std::max(gauge->peak, ++gauge->now);
    (void)co_await sleep_for(1s);
    --gauge->now;
    semaphore->release();
}

TEST(SemaphoreTest, LimitsConcurrencyInFifoOrder) {
    ManualLoop manual;
    Semaphore semaphore(2);
    Gauge gauge;
    std::vector<int> order;
    TaskScope scope(manual.loop());
    for (int id = 1; id <= 5; ++id) {
        scope.spawn(use_slot(&semaphore, &gauge, &order, id));
    }
    manual.pump();
    EXPECT_EQ(order, (std::vector<int>{1, 2}));
    EXPECT_EQ(semaphore.available(), 0U);
    manual.advance(1s);
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3, 4}));
    manual.advance(1s);
    manual.advance(1s);
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3, 4, 5}));
    EXPECT_EQ(gauge.peak, 2);
    EXPECT_EQ(scope.size(), 0U);
    EXPECT_EQ(semaphore.available(), 2U);
}

TEST(SemaphoreTest, TryAcquireRespectsWaiters) {
    ManualLoop manual;
    Semaphore semaphore(1);
    EXPECT_TRUE(semaphore.try_acquire());
    EXPECT_FALSE(semaphore.try_acquire());
    Gauge gauge;
    std::vector<int> order;
    TaskScope scope(manual.loop());
    scope.spawn(use_slot(&semaphore, &gauge, &order, 1));
    manual.pump();
    EXPECT_TRUE(order.empty());
    semaphore.release(); // goes to the waiting task, not to a later try_acquire
    EXPECT_FALSE(semaphore.try_acquire());
    manual.pump();
    EXPECT_EQ(order, (std::vector<int>{1}));
    manual.advance(1s);
    EXPECT_TRUE(semaphore.try_acquire());
    semaphore.release();
}

TEST(SemaphoreTest, CancelledWaiterTakesNoPermit) {
    ManualLoop manual;
    Semaphore semaphore(0);
    Gauge gauge;
    std::vector<int> order;
    TaskScope cancelled(manual.loop());
    TaskScope kept(manual.loop());
    cancelled.spawn(use_slot(&semaphore, &gauge, &order, 1));
    kept.spawn(use_slot(&semaphore, &gauge, &order, 2));
    manual.pump();
    cancelled.request_stop();
    manual.pump();
    EXPECT_EQ(order, (std::vector<int>{-1}));
    semaphore.release();
    manual.pump();
    EXPECT_EQ(order, (std::vector<int>{-1, 2}));
    manual.advance(1s);
    EXPECT_EQ(semaphore.available(), 1U);
}

TEST(SemaphoreTest, ReleaseMany) {
    ManualLoop manual;
    Semaphore semaphore(0);
    Gauge gauge;
    std::vector<int> order;
    TaskScope scope(manual.loop());
    for (int id = 1; id <= 3; ++id) {
        scope.spawn(use_slot(&semaphore, &gauge, &order, id));
    }
    manual.pump();
    semaphore.release(5);
    manual.pump();
    EXPECT_EQ(order, (std::vector<int>{1, 2, 3}));
    EXPECT_EQ(semaphore.available(), 2U);
    manual.advance(1s);
    EXPECT_EQ(semaphore.available(), 5U);
}

// Writes "<id>[" ... "]" with a suspension between: the mutex keeps the parts together.
Task<void> write_locked(Mutex* mutex, std::string* out, char id) {
    Result<Mutex::Guard> lock = co_await mutex->lock();
    if (!lock) {
        out->push_back('x');
        co_return;
    }
    out->push_back(id);
    out->push_back('[');
    (void)co_await sleep_for(1s);
    out->push_back(']');
}

TEST(MutexTest, ExclusiveAcrossSuspensionsInFifoOrder) {
    ManualLoop manual;
    Mutex mutex;
    std::string out;
    TaskScope scope(manual.loop());
    scope.spawn(write_locked(&mutex, &out, 'a'));
    scope.spawn(write_locked(&mutex, &out, 'b'));
    scope.spawn(write_locked(&mutex, &out, 'c'));
    manual.pump();
    EXPECT_TRUE(mutex.locked());
    EXPECT_EQ(out, "a[");
    manual.advance(1s);
    manual.advance(1s);
    manual.advance(1s);
    EXPECT_EQ(out, "a[]b[]c[]");
    EXPECT_FALSE(mutex.locked());
}

TEST(MutexTest, TryLock) {
    Mutex mutex;
    std::optional<Mutex::Guard> guard = mutex.try_lock();
    ASSERT_TRUE(guard.has_value());
    EXPECT_TRUE(guard->owns_lock());
    EXPECT_TRUE(mutex.locked());
    EXPECT_FALSE(mutex.try_lock().has_value());
    Mutex::Guard moved = std::move(*guard);
    EXPECT_FALSE(guard->owns_lock()); // NOLINT(bugprone-use-after-move)
    moved.unlock();
    EXPECT_FALSE(mutex.locked());
    EXPECT_TRUE(mutex.try_lock().has_value()); // a temporary guard: locked and unlocked
    EXPECT_FALSE(mutex.locked());
}

TEST(MutexTest, CancelledLockLeavesTheQueue) {
    ManualLoop manual;
    Mutex mutex;
    std::string out;
    TaskScope first(manual.loop());
    TaskScope cancelled(manual.loop());
    first.spawn(write_locked(&mutex, &out, 'a'));
    cancelled.spawn(write_locked(&mutex, &out, 'b'));
    manual.pump();
    cancelled.request_stop();
    manual.pump();
    EXPECT_EQ(out, "a[x");
    manual.advance(1s);
    EXPECT_EQ(out, "a[x]");
    EXPECT_FALSE(mutex.locked());
}

TEST(SyncDeathTest, DestroyingAWaitedEventFails) {
    EXPECT_DEATH_IF_SUPPORTED(
        {
            ManualLoop manual;
            std::vector<std::string> log;
            TaskScope scope(manual.loop());
            auto event = std::make_unique<Event>();
            scope.spawn(wait_event(event.get(), &log, "a"));
            manual.pump();
            event.reset();
        },
        "tasks wait on it");
}

} // namespace
} // namespace degitx::async::test
