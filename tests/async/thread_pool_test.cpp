#include <degitx/async/thread_pool.hpp>

#include <gtest/gtest.h>
#include <support/joining_thread.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace degitx::async {
namespace {

using namespace std::chrono_literals;

std::unique_ptr<ThreadPool> make_pool(std::size_t workers) {
    Result<std::unique_ptr<ThreadPool>> pool = ThreadPool::create({.workers = workers});
    EXPECT_TRUE(pool.has_value());
    return *std::move(pool);
}

TEST(ThreadPoolTest, DefaultSize) {
    Result<std::unique_ptr<ThreadPool>> pool = ThreadPool::create();
    ASSERT_TRUE(pool.has_value());
    EXPECT_GE((*pool)->workers(), 1U);
    EXPECT_EQ((*pool)->concurrency(), (*pool)->workers() + 1);
}

TEST(ThreadPoolTest, ParallelForVisitsEveryIndexOnce) {
    auto pool = make_pool(3);
    for (const std::int64_t n :
         {std::int64_t{1}, std::int64_t{7}, std::int64_t{1000}, std::int64_t{100003}}) {
        for (const std::int64_t grain : {std::int64_t{1}, std::int64_t{16}, std::int64_t{5000}}) {
            std::vector<std::atomic<int>> visits(static_cast<std::size_t>(n));
            pool->parallel_for(n, grain, [&](std::int64_t begin, std::int64_t end) {
                ASSERT_LT(begin, end);
                ASSERT_TRUE(end - begin >= std::min(grain, n) || end == n);
                for (std::int64_t i = begin; i < end; ++i) {
                    visits[static_cast<std::size_t>(i)].fetch_add(1, std::memory_order_relaxed);
                }
            });
            for (std::size_t i = 0; i < visits.size(); ++i) {
                ASSERT_EQ(visits[i].load(), 1) << "n " << n << " grain " << grain << " i " << i;
            }
        }
    }
    int calls = 0;
    pool->parallel_for(0, 1, [&](std::int64_t, std::int64_t) { ++calls; });
    pool->parallel_for(-5, 1, [&](std::int64_t, std::int64_t) { ++calls; });
    EXPECT_EQ(calls, 0);
}

TEST(ThreadPoolTest, ThreadIndexes) {
    auto pool = make_pool(3);
    EXPECT_EQ(ThreadPool::current_thread_index(), -1);
    std::mutex mutex;
    std::set<int> indexes;
    pool->parallel_for(1 << 16, 1, [&](std::int64_t, std::int64_t) {
        const int index = ThreadPool::current_thread_index();
        const std::lock_guard lock(mutex);
        indexes.insert(index);
        std::this_thread::sleep_for(1ms); // give every worker a chance to join
    });
    EXPECT_TRUE(indexes.contains(0)); // the caller works too
    for (const int index : indexes) {
        EXPECT_GE(index, 0);
        EXPECT_LE(index, 3);
    }
    EXPECT_EQ(ThreadPool::current_thread_index(), -1);
}

TEST(ThreadPoolTest, NestedParallelForRunsInline) {
    auto pool = make_pool(2);
    std::atomic<std::int64_t> sum{0};
    pool->parallel_for(8, 1, [&](std::int64_t begin, std::int64_t end) {
        for (std::int64_t i = begin; i < end; ++i) {
            const int outer = ThreadPool::current_thread_index();
            pool->parallel_for(100, 1, [&](std::int64_t b, std::int64_t e) {
                EXPECT_EQ(b, 0); // inline: one call with the whole range
                EXPECT_EQ(e, 100);
                EXPECT_EQ(ThreadPool::current_thread_index(), outer);
                sum.fetch_add(e - b);
            });
        }
    });
    EXPECT_EQ(sum.load(), 800);
}

TEST(ThreadPoolTest, ConcurrentParallelForCallsAreSerialized) {
    auto pool = make_pool(3);
    std::atomic<std::int64_t> total{0};
    {
        std::vector<test::JoiningThread> callers;
        for (int c = 0; c < 4; ++c) {
            callers.emplace_back([&] {
                for (int round = 0; round < 50; ++round) {
                    pool->parallel_for(1000, 10, [&](std::int64_t begin, std::int64_t end) {
                        total.fetch_add(end - begin, std::memory_order_relaxed);
                    });
                }
            });
        }
    }
    EXPECT_EQ(total.load(), 4 * 50 * 1000);
}

TEST(ThreadPoolTest, SubmitRunsTasksInOrderOnOneWorker) {
    auto pool = make_pool(1);
    std::vector<int> order;
    std::atomic<int> done{0};
    for (int i = 0; i < 1000; ++i) {
        pool->submit([&order, &done, i] {
            order.push_back(i); // one worker: no data race
            done.fetch_add(1, std::memory_order_release);
        });
    }
    while (done.load(std::memory_order_acquire) < 1000) {
        std::this_thread::yield();
    }
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(order[static_cast<std::size_t>(i)], i);
    }
}

TEST(ThreadPoolTest, SubmitFromManyThreadsAndFromTasks) {
    auto pool = make_pool(4);
    std::atomic<int> runs{0};
    {
        std::vector<test::JoiningThread> submitters;
        for (int t = 0; t < 4; ++t) {
            submitters.emplace_back([&] {
                for (int i = 0; i < 500; ++i) {
                    pool->submit([&] {
                        runs.fetch_add(1);
                        pool->submit([&] { runs.fetch_add(1); }); // a task submitting a task
                    });
                    if (i % 50 == 0) {
                        std::this_thread::sleep_for(100us); // let workers fall asleep sometimes
                    }
                }
            });
        }
    }
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (runs.load() < 4000 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_EQ(runs.load(), 4000);
}

TEST(ThreadPoolTest, DestructorRunsQueuedTasks) {
    std::atomic<int> runs{0};
    {
        auto pool = make_pool(2);
        for (int i = 0; i < 100; ++i) {
            pool->submit([&] {
                std::this_thread::sleep_for(100us);
                runs.fetch_add(1);
            });
        }
    }
    EXPECT_EQ(runs.load(), 100);
}

TEST(ThreadPoolTest, ParallelForWhileWorkersAreBusy) {
    // A long task occupies one worker; a parallel loop still completes with the others and
    // the caller. The flags outlive the pool: the long task may read them until it is joined.
    std::atomic<bool> release{false};
    std::atomic<bool> started{false};
    auto pool = make_pool(2);
    pool->submit([&] {
        started = true;
        while (!release.load()) {
            std::this_thread::sleep_for(1ms);
        }
    });
    while (!started.load()) {
        std::this_thread::yield();
    }
    std::atomic<std::int64_t> sum{0};
    pool->parallel_for(10000, 100,
                       [&](std::int64_t begin, std::int64_t end) { sum.fetch_add(end - begin); });
    EXPECT_EQ(sum.load(), 10000);
    release = true;
}

TEST(ThreadPoolTest, ParallelForInsideATask) {
    auto pool = make_pool(3);
    std::atomic<std::int64_t> sum{0};
    std::atomic<bool> done{false};
    pool->submit([&] {
        pool->parallel_for(
            10000, 10, [&](std::int64_t begin, std::int64_t end) { sum.fetch_add(end - begin); });
        done = true;
    });
    while (!done.load()) {
        std::this_thread::yield();
    }
    EXPECT_EQ(sum.load(), 10000);
}

} // namespace
} // namespace degitx::async
