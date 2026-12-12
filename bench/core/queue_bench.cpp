// Queue throughput: SpscQueue and MpmcQueue vs a mutex-protected std::deque.
//
// Benchmark threads come in pairs: even thread indices produce, odd ones consume, each moving
// one item per iteration (Google Benchmark runs the same number of iterations on every thread,
// so all produced items are consumed). The reported rate is items per second per thread.

#include <degitx/core/cpu_relax.hpp>
#include <degitx/core/mpmc_queue.hpp>
#include <degitx/core/spsc_queue.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>

namespace {

constexpr std::size_t kCapacity = 1024;

void backoff(int& spins) {
    if (++spins < 64) {
        degitx::cpu_relax();
    } else {
        std::this_thread::yield();
    }
}

class MutexQueue {
public:
    explicit MutexQueue(std::size_t capacity) : capacity_(capacity) {}

    bool try_push(std::uint64_t value) {
        const std::scoped_lock lock(mutex_);
        if (items_.size() == capacity_) {
            return false;
        }
        items_.push_back(value);
        return true;
    }

    bool try_pop(std::uint64_t& out) {
        const std::scoped_lock lock(mutex_);
        if (items_.empty()) {
            return false;
        }
        out = items_.front();
        items_.pop_front();
        return true;
    }

private:
    std::mutex mutex_;
    std::deque<std::uint64_t> items_;
    std::size_t capacity_;
};

template <class Queue>
void BM_Transfer(benchmark::State& state) {
    static Queue queue(kCapacity);
    const bool producer = state.thread_index() % 2 == 0;
    std::uint64_t value = 0;
    for (auto _ : state) {
        int spins = 0;
        if (producer) {
            while (!queue.try_push(value)) {
                backoff(spins);
            }
            ++value;
        } else {
            while (!queue.try_pop(value)) {
                backoff(spins);
            }
        }
    }
    benchmark::DoNotOptimize(value);
    state.SetItemsProcessed(state.iterations());
}

BENCHMARK(BM_Transfer<degitx::SpscQueue<std::uint64_t>>)->Threads(2)->UseRealTime();
BENCHMARK(BM_Transfer<degitx::MpmcQueue<std::uint64_t>>)->Threads(2)->Threads(4)->UseRealTime();
BENCHMARK(BM_Transfer<MutexQueue>)->Threads(2)->Threads(4)->UseRealTime();

// Single-threaded cost of one push + pop (no contention): the floor for the numbers above.
template <class Queue>
void BM_PushPopUncontended(benchmark::State& state) {
    Queue queue(kCapacity);
    std::uint64_t value = 0;
    for (auto _ : state) {
        static_cast<void>(queue.try_push(value));
        static_cast<void>(queue.try_pop(value));
        benchmark::DoNotOptimize(value);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PushPopUncontended<degitx::SpscQueue<std::uint64_t>>);
BENCHMARK(BM_PushPopUncontended<degitx::MpmcQueue<std::uint64_t>>);
BENCHMARK(BM_PushPopUncontended<MutexQueue>);

} // namespace
