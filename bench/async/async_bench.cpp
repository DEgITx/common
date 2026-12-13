// Event loop and thread pool costs (librats bench_poller methodology for the I/O part: real
// loopback sockets, the real poller, nothing mocked).
//
//   post_round_trip     another thread posts a task to a sleeping loop and waits for it to run:
//                       wake-up + dispatch latency;
//   post_throughput     one thread posts a stream of tasks to a running loop (coalesced wake-ups);
//   timer_add_cancel    add + release of a timer with N others pending;
//   timer_fire          per-timer cost of firing a batch of due timers;
//   io_ping             one byte through one ready socket out of N registered: cost per event as
//                       the registered set grows; reports_per_message must stay 1.00;
//   parallel_for        fork-join overhead of an almost empty loop;
//   submit              tasks per second through the FIFO queue.

#include <degitx/async/async.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "async/sockets.hpp"

namespace degitx::async {
namespace {

using namespace std::chrono_literals;

std::unique_ptr<EventLoop> make_loop(Clock* clock = nullptr) {
    return *EventLoop::create({.clock = clock});
}

// A loop running on its own thread until destroyed.
class LoopThread {
public:
    LoopThread() : loop_(make_loop()), thread_([this] { static_cast<void>(loop_->run()); }) {}
    LoopThread(const LoopThread&) = delete;
    LoopThread& operator=(const LoopThread&) = delete;
    LoopThread(LoopThread&&) = delete;
    LoopThread& operator=(LoopThread&&) = delete;
    ~LoopThread() {
        loop_->stop();
        thread_.join();
    }
    EventLoop& operator*() const noexcept { return *loop_; }
    EventLoop* operator->() const noexcept { return loop_.get(); }

private:
    std::unique_ptr<EventLoop> loop_;
    std::thread thread_;
};

void BM_post_round_trip(benchmark::State& state) {
    LoopThread loop;
    std::atomic<std::uint64_t> done{0};
    std::uint64_t sent = 0;
    for (auto _ : state) {
        ++sent;
        loop->post([&] { done.fetch_add(1, std::memory_order_release); });
        while (done.load(std::memory_order_acquire) != sent) {
        }
    }
}
BENCHMARK(BM_post_round_trip)->UseRealTime();

void BM_post_throughput(benchmark::State& state) {
    LoopThread loop;
    std::atomic<std::uint64_t> done{0};
    constexpr std::uint64_t kBatch = 1000;
    std::uint64_t sent = 0;
    for (auto _ : state) {
        for (std::uint64_t i = 0; i < kBatch; ++i) {
            loop->post([&] { done.fetch_add(1, std::memory_order_relaxed); });
        }
        sent += kBatch;
        while (done.load(std::memory_order_relaxed) != sent) {
            std::this_thread::yield();
        }
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(sent));
}
BENCHMARK(BM_post_throughput)->UseRealTime();

void BM_timer_add_cancel(benchmark::State& state) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    std::vector<Timer> others;
    for (std::int64_t i = 0; i < state.range(0); ++i) {
        others.push_back(loop->add_timer(std::chrono::seconds(1 + (i * 7919) % 3600), [] {}));
    }
    std::int64_t i = 0;
    for (auto _ : state) {
        Timer timer = loop->add_timer(std::chrono::seconds(1 + (++i * 104729) % 3600), [] {});
        timer.release();
    }
    others.clear();
}
BENCHMARK(BM_timer_add_cancel)->Arg(0)->Arg(1000)->Arg(100000);

void BM_timer_fire(benchmark::State& state) {
    ManualClock clock;
    auto loop = make_loop(&clock);
    constexpr std::size_t kBatch = 1000;
    std::vector<Timer> timers;
    timers.reserve(kBatch);
    std::uint64_t fired = 0;
    for (std::size_t i = 0; i < kBatch; ++i) {
        timers.push_back(loop->add_timer(std::chrono::milliseconds(1 + i % 10), [&] { ++fired; }));
    }
    for (auto _ : state) {
        state.PauseTiming();
        for (std::size_t i = 0; i < kBatch; ++i) {
            timers[i].reset(std::chrono::milliseconds(1 + i % 10));
        }
        clock.advance(10ms);
        state.ResumeTiming();
        benchmark::DoNotOptimize(loop->run_once(0s));
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(fired));
    timers.clear();
}
BENCHMARK(BM_timer_fire);

void BM_io_ping(benchmark::State& state) {
    auto loop = make_loop();
    const auto registered = static_cast<std::size_t>(state.range(0));
    std::vector<test::TcpPair> pairs(registered);
    std::vector<Watch> watches;
    std::uint64_t reports = 0;
    for (std::size_t i = 0; i < registered; ++i) {
        pairs[i] = test::make_tcp_pair();
        watches.push_back(*loop->watch(pairs[i].b.get(), Interest::read, [&, i](IoEvents) {
            ++reports;
            static_cast<void>(test::drain(pairs[i].b));
        }));
    }
    const test::TcpPair& active = pairs[registered / 2];
    std::uint64_t messages = 0;
    for (auto _ : state) {
        static_cast<void>(test::send_some(active.a, "x"));
        ++messages;
        while (reports < messages) {
            benchmark::DoNotOptimize(loop->run_once());
        }
        // Drained: an extra report here would be a wasted wake-up.
        benchmark::DoNotOptimize(loop->run_once(0s));
    }
    state.counters["reports_per_message"] =
        static_cast<double>(reports) / static_cast<double>(messages);
    watches.clear();
}
// At most 400 pairs: 800 descriptors stay under the common 1024 limit of Linux CI runners.
BENCHMARK(BM_io_ping)->Arg(1)->Arg(100)->Arg(400)->UseRealTime();

void BM_parallel_for(benchmark::State& state) {
    auto pool = *ThreadPool::create();
    const auto n = static_cast<std::int64_t>(pool->concurrency()) * 4;
    std::atomic<std::int64_t> sink{0};
    for (auto _ : state) {
        pool->parallel_for(n, 1, [&](std::int64_t begin, std::int64_t end) {
            sink.fetch_add(end - begin, std::memory_order_relaxed);
        });
    }
    state.counters["threads"] = static_cast<double>(pool->concurrency());
}
BENCHMARK(BM_parallel_for)->UseRealTime();

void BM_submit(benchmark::State& state) {
    auto pool = *ThreadPool::create({.workers = 4});
    std::atomic<std::uint64_t> done{0};
    constexpr std::uint64_t kBatch = 1000;
    std::uint64_t sent = 0;
    for (auto _ : state) {
        for (std::uint64_t i = 0; i < kBatch; ++i) {
            pool->submit([&] { done.fetch_add(1, std::memory_order_relaxed); });
        }
        sent += kBatch;
        while (done.load(std::memory_order_relaxed) != sent) {
            std::this_thread::yield();
        }
    }
    state.SetItemsProcessed(static_cast<std::int64_t>(sent));
}
BENCHMARK(BM_submit)->UseRealTime();

} // namespace
} // namespace degitx::async
