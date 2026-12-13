// offload(pool, fn): blocking work on the pool, the task resumes on its loop.

#include <degitx/async/offload.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <memory>
#include <string>
#include <thread>

#include "async/task_helpers.hpp"

namespace degitx::async::test {
namespace {

std::unique_ptr<ThreadPool> new_pool() {
    auto pool = ThreadPool::create({.workers = 2});
    DEGITX_CHECK(pool.has_value());
    return *std::move(pool);
}

std::unique_ptr<EventLoop> new_loop() {
    auto loop = EventLoop::create();
    DEGITX_CHECK(loop.has_value());
    return *std::move(loop);
}

struct Seen {
    std::thread::id worker;
    std::thread::id after;
};

Task<int> compute(ThreadPool* pool, Seen* seen) {
    const int value = co_await offload(*pool, [seen] {
        seen->worker = std::this_thread::get_id();
        return 6 * 7;
    });
    seen->after = std::this_thread::get_id();
    co_return value;
}

TEST(OffloadTest, RunsOnAWorkerAndResumesOnTheLoop) {
    auto pool = new_pool();
    auto loop = new_loop();
    Seen seen;
    EXPECT_EQ(sync_wait(*loop, compute(pool.get(), &seen)), 42);
    EXPECT_NE(seen.worker, std::this_thread::get_id());
    EXPECT_EQ(seen.after, std::this_thread::get_id());
}

Task<void> touch(ThreadPool* pool, std::atomic<int>* counter) {
    co_await offload(*pool, [counter] { counter->fetch_add(1); });
}

TEST(OffloadTest, VoidFunction) {
    auto pool = new_pool();
    auto loop = new_loop();
    std::atomic<int> counter{0};
    sync_wait(*loop, touch(pool.get(), &counter));
    EXPECT_EQ(counter.load(), 1);
}

Task<std::unique_ptr<std::string>> make_text(ThreadPool* pool) {
    co_return co_await offload(*pool, [] { return std::make_unique<std::string>("text"); });
}

TEST(OffloadTest, MoveOnlyResult) {
    auto pool = new_pool();
    auto loop = new_loop();
    const std::unique_ptr<std::string> text = sync_wait(*loop, make_text(pool.get()));
    ASSERT_NE(text, nullptr);
    EXPECT_EQ(*text, "text");
}

Task<void> many(ThreadPool* pool, std::atomic<int>* counter, int count) {
    TaskScope scope(co_await current_loop());
    for (int i = 0; i < count; ++i) {
        scope.spawn(touch(pool, counter));
    }
    co_await scope.join();
}

TEST(OffloadTest, ManyConcurrentOffloads) {
    auto pool = new_pool();
    auto loop = new_loop();
    std::atomic<int> counter{0};
    sync_wait(*loop, many(pool.get(), &counter, 1000));
    EXPECT_EQ(counter.load(), 1000);
}

} // namespace
} // namespace degitx::async::test
