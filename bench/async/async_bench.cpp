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
//   end_of_turn         N callbacks in one iteration that each want one shared piece of work done
//                       when the iteration ends (a batched flush): by one defer() per iteration
//                       (defer:1), against calling it by hand after run_once() (defer:0);
//   parallel_for        fork-join overhead of an almost empty loop;
//   submit              tasks per second through the FIFO queue.
//
// Coroutines (per item):
//   task_await          create a task, await it, it returns at once (frame allocation included);
//   spawn_join          spawn a task that returns at once into a scope, join the scope;
//   yield               one co_await yield() (a deferred resume);
//   with_timeout        with_timeout around a task that returns at once (timer, stop source);
//   when_all            when_all of two tasks that return at once;
//   mutex               lock and unlock an uncontended async::Mutex;
//   channel_same_loop   one value from a producer task to a consumer task on the same loop;
//   channel_threads     the same across two threads, each with its own loop;
//   offload             a round trip to the thread pool and back to the loop;
//   readiness_ping      one byte each way between two tasks over loopback TCP, waiting with
//                       Readiness (compare with io_ping, the callback equivalent).

#include <degitx/async/async.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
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
std::unique_ptr<LoopThread> start_loop() {
    std::unique_ptr<LoopThread> thread = *LoopThread::create();
    static_cast<void>(thread->start());
    return thread;
}

void BM_post_round_trip(benchmark::State& state) {
    const std::unique_ptr<LoopThread> thread = start_loop();
    EventLoop& loop = thread->loop();
    std::atomic<std::uint64_t> done{0};
    std::uint64_t sent = 0;
    for (auto _ : state) {
        ++sent;
        loop.post([&] { done.fetch_add(1, std::memory_order_release); });
        while (done.load(std::memory_order_acquire) != sent) {
        }
    }
}
BENCHMARK(BM_post_round_trip)->UseRealTime();

void BM_post_throughput(benchmark::State& state) {
    const std::unique_ptr<LoopThread> thread = start_loop();
    EventLoop& loop = thread->loop();
    std::atomic<std::uint64_t> done{0};
    constexpr std::uint64_t kBatch = 1000;
    std::uint64_t sent = 0;
    for (auto _ : state) {
        for (std::uint64_t i = 0; i < kBatch; ++i) {
            loop.post([&] { done.fetch_add(1, std::memory_order_relaxed); });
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

void BM_end_of_turn(benchmark::State& state) {
    auto loop = make_loop();
    const bool use_defer = state.range(0) != 0;
    const std::int64_t callbacks = state.range(1);
    std::vector<std::int64_t> dirty;
    std::int64_t flushed = 0;
    const auto flush = [&] {
        flushed += static_cast<std::int64_t>(dirty.size());
        dirty.clear();
    };
    for (auto _ : state) {
        for (std::int64_t i = 0; i < callbacks; ++i) {
            loop->post([&, i] {
                if (use_defer && dirty.empty()) {
                    loop->defer([&flush] { flush(); });
                }
                dirty.push_back(i);
            });
        }
        benchmark::DoNotOptimize(loop->run_once(0s));
        if (!use_defer) {
            flush();
        }
    }
    if (flushed != state.iterations() * callbacks) {
        state.SkipWithError("work left over");
    }
}
BENCHMARK(BM_end_of_turn)->ArgNames({"defer", "callbacks"})->ArgsProduct({{0, 1}, {1, 64}});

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

// --- Coroutines ---------------------------------------------------------------------------

constexpr std::int64_t kItems = 1000;

Task<int> immediate(int value) {
    co_return value;
}

Task<void> await_many(std::int64_t count) {
    int sum = 0;
    for (std::int64_t i = 0; i < count; ++i) {
        sum += co_await immediate(1);
    }
    benchmark::DoNotOptimize(sum);
}

void BM_task_await(benchmark::State& state) {
    auto loop = make_loop();
    for (auto _ : state) {
        sync_wait(*loop, await_many(kItems));
    }
    state.SetItemsProcessed(state.iterations() * kItems);
}
BENCHMARK(BM_task_await);

Task<void> nothing() {
    co_return;
}

Task<void> spawn_many(std::int64_t count) {
    TaskScope scope(co_await current_loop());
    for (std::int64_t i = 0; i < count; ++i) {
        scope.spawn(nothing());
    }
    co_await scope.join();
}

void BM_spawn_join(benchmark::State& state) {
    auto loop = make_loop();
    for (auto _ : state) {
        sync_wait(*loop, spawn_many(kItems));
    }
    state.SetItemsProcessed(state.iterations() * kItems);
}
BENCHMARK(BM_spawn_join);

Task<void> yield_many(std::int64_t count) {
    for (std::int64_t i = 0; i < count; ++i) {
        co_await yield();
    }
}

void BM_yield(benchmark::State& state) {
    auto loop = make_loop();
    for (auto _ : state) {
        sync_wait(*loop, yield_many(kItems));
    }
    state.SetItemsProcessed(state.iterations() * kItems);
}
BENCHMARK(BM_yield);

Task<Result<int>> immediate_result(int value) {
    co_return value;
}

Task<void> timeout_many(std::int64_t count) {
    int sum = 0;
    for (std::int64_t i = 0; i < count; ++i) {
        sum += *co_await with_timeout(immediate_result(1), 10s);
    }
    benchmark::DoNotOptimize(sum);
}

void BM_with_timeout(benchmark::State& state) {
    auto loop = make_loop();
    for (auto _ : state) {
        sync_wait(*loop, timeout_many(kItems));
    }
    state.SetItemsProcessed(state.iterations() * kItems);
}
BENCHMARK(BM_with_timeout);

Task<void> when_all_many(std::int64_t count) {
    int sum = 0;
    for (std::int64_t i = 0; i < count; ++i) {
        auto [a, b] = co_await when_all(immediate(1), immediate(2));
        sum += a + b;
    }
    benchmark::DoNotOptimize(sum);
}

void BM_when_all(benchmark::State& state) {
    auto loop = make_loop();
    for (auto _ : state) {
        sync_wait(*loop, when_all_many(kItems));
    }
    state.SetItemsProcessed(state.iterations() * kItems);
}
BENCHMARK(BM_when_all);

Task<void> lock_many(Mutex* mutex, std::int64_t count) {
    for (std::int64_t i = 0; i < count; ++i) {
        Result<Mutex::Guard> guard = co_await mutex->lock();
        benchmark::DoNotOptimize(guard);
    }
}

void BM_mutex(benchmark::State& state) {
    auto loop = make_loop();
    Mutex mutex;
    for (auto _ : state) {
        sync_wait(*loop, lock_many(&mutex, kItems));
    }
    state.SetItemsProcessed(state.iterations() * kItems);
}
BENCHMARK(BM_mutex);

Task<void> produce(Channel<std::int64_t>* channel, std::int64_t count) {
    for (std::int64_t i = 0; i < count; ++i) {
        static_cast<void>(co_await channel->send(i));
    }
}

Task<void> consume_all(Channel<std::int64_t>* channel, std::int64_t count) {
    std::int64_t sum = 0;
    for (std::int64_t i = 0; i < count; ++i) {
        Result<std::optional<std::int64_t>> value = co_await channel->receive();
        sum += value->value_or(0);
    }
    benchmark::DoNotOptimize(sum);
}

Task<void> pass_through(Channel<std::int64_t>* channel, std::int64_t count) {
    TaskScope scope(co_await current_loop());
    scope.spawn(produce(channel, count));
    scope.spawn(consume_all(channel, count));
    co_await scope.join();
}

void BM_channel_same_loop(benchmark::State& state) {
    auto loop = make_loop();
    Channel<std::int64_t> channel(64);
    constexpr std::int64_t kValues = 100'000;
    for (auto _ : state) {
        sync_wait(*loop, pass_through(&channel, kValues));
    }
    state.SetItemsProcessed(state.iterations() * kValues);
}
BENCHMARK(BM_channel_same_loop);

void BM_channel_threads(benchmark::State& state) {
    auto loop = make_loop();
    Channel<std::int64_t> channel(64);
    constexpr std::int64_t kValues = 100'000;
    for (auto _ : state) {
        std::thread producer([&channel] {
            auto producer_loop = make_loop();
            sync_wait(*producer_loop, produce(&channel, kValues));
        });
        sync_wait(*loop, consume_all(&channel, kValues));
        producer.join();
    }
    state.SetItemsProcessed(state.iterations() * kValues);
}
BENCHMARK(BM_channel_threads)->UseRealTime();

Task<void> offload_many(ThreadPool* pool, std::int64_t count) {
    std::int64_t sum = 0;
    for (std::int64_t i = 0; i < count; ++i) {
        sum += co_await offload(*pool, [i] { return i; });
    }
    benchmark::DoNotOptimize(sum);
}

void BM_offload(benchmark::State& state) {
    auto loop = make_loop();
    auto pool = *ThreadPool::create({.workers = 1});
    constexpr std::int64_t kRounds = 100;
    for (auto _ : state) {
        sync_wait(*loop, offload_many(pool.get(), kRounds));
    }
    state.SetItemsProcessed(state.iterations() * kRounds);
}
BENCHMARK(BM_offload)->UseRealTime();

Task<void> echo(Readiness* io, const test::Socket* socket, std::int64_t count) {
    std::array<char, 16> buffer{};
    for (std::int64_t done = 0; done < count;) {
        if (test::receive_some(*socket, buffer) <= 0) {
            static_cast<void>(co_await io->readable());
            continue;
        }
        static_cast<void>(test::send_some(*socket, "x"));
        ++done;
    }
}

Task<void> ping(Readiness* io, const test::Socket* socket, std::int64_t count) {
    std::array<char, 16> buffer{};
    for (std::int64_t i = 0; i < count; ++i) {
        static_cast<void>(test::send_some(*socket, "x"));
        while (test::receive_some(*socket, buffer) <= 0) {
            static_cast<void>(co_await io->readable());
        }
    }
}

Task<void> ping_pong(Readiness* a, const test::Socket* sa, Readiness* b, const test::Socket* sb,
                     std::int64_t count) {
    TaskScope scope(co_await current_loop());
    scope.spawn(echo(b, sb, count));
    scope.spawn(ping(a, sa, count));
    co_await scope.join();
}

void BM_readiness_ping(benchmark::State& state) {
    auto loop = make_loop();
    test::TcpPair pair = test::make_tcp_pair();
    Readiness a = *Readiness::create(*loop, pair.a.get());
    Readiness b = *Readiness::create(*loop, pair.b.get());
    constexpr std::int64_t kRounds = 1000;
    for (auto _ : state) {
        sync_wait(*loop, ping_pong(&a, &pair.a, &b, &pair.b, kRounds));
    }
    state.SetItemsProcessed(state.iterations() * kRounds);
}
BENCHMARK(BM_readiness_ping)->UseRealTime();

} // namespace
} // namespace degitx::async
