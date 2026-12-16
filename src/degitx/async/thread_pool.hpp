#pragma once

// ThreadPool: worker threads for CPU-parallel loops and for blocking work kept off event loops.
//
//   DEGITX_TRY_ASSIGN(std::unique_ptr<async::ThreadPool> pool, async::ThreadPool::create());
//   pool->parallel_for(pixels.size(), 4096, [&](std::int64_t begin, std::int64_t end) {
//       for (std::int64_t i = begin; i < end; ++i) { shade(pixels[i]); }
//   });                                                       // returns when every chunk is done
//   pool->submit([&loop, path] {                              // FIFO, fire and forget
//       auto bytes = sys::read_file(path);                    // blocking: fine here
//       loop.post([bytes = ...] { ... });                     // hand the result back
//   });
//
// parallel_for (the fork-join design of ii): the range is cut into about four chunks per
// thread, handed out dynamically, which balances hybrid CPUs (performance and efficiency cores).
// The calling thread works too. Calls from several threads are serialized; a call from inside a
// parallel_for body of the same pool runs inline. Idle workers spin briefly (back-to-back loops
// stay cheap), then sleep: an idle pool uses no CPU.
//
// submit: tasks run in FIFO order on the same workers, between parallel loops; a long task
// occupies its worker (parallel loops still finish, with the others and the caller). Use it for
// blocking calls (files, getaddrinfo, SQLite) that must not run on an event loop thread.
//
// Errors: tasks and bodies cannot fail and must not throw (an exception terminates). The
// destructor runs every task already submitted, then joins the workers; no submit() may race
// with it.
//
// Thread-safety: parallel_for and submit may be called from any thread, including workers.

#include <degitx/core/compiler.hpp>
#include <degitx/core/cpu_relax.hpp>
#include <degitx/core/export.hpp>
#include <degitx/core/function_ref.hpp>
#include <degitx/core/inplace_function.hpp>
#include <degitx/core/result.hpp>
#include <degitx/core/ring_buffer.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace degitx::async {

struct ThreadPoolOptions {
    // Worker threads. 0: one per logical CPU minus one (the thread calling parallel_for works
    // too), at least one.
    std::size_t workers = 0;
    // How long an idle worker spins before it sleeps.
    std::chrono::microseconds spin = std::chrono::microseconds(50);
    // Thread names are "<name>-<index>", shown in debuggers and profilers.
    std::string name = "degitx-pool";
};

DEGITX_DISABLE_PADDING_WARNING_BEGIN

// The atomics written by different threads sit on separate cache lines, padded on purpose.
class ThreadPool { // NOLINT(clang-analyzer-optin.performance.Padding)
    struct PrivateTag {};

public:
    using Task = InplaceFunction<void()>;

    // Fails if a thread cannot be started (resource limits); no thread is left running then.
    [[nodiscard]] DEGITX_API static Result<std::unique_ptr<ThreadPool>>
    create(const ThreadPoolOptions& options = {});

    // For create() only (the tag is private).
    DEGITX_API ThreadPool(PrivateTag tag, const ThreadPoolOptions& options);
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;
    ThreadPool(ThreadPool&&) = delete;
    ThreadPool& operator=(ThreadPool&&) = delete;
    DEGITX_API ~ThreadPool();

    [[nodiscard]] std::size_t workers() const noexcept { return workers_.size(); }

    // Threads executing a parallel_for: the workers and the caller.
    [[nodiscard]] std::size_t concurrency() const noexcept { return workers_.size() + 1; }

    // Calls fn(begin, end) for consecutive chunks of [0, n), each at least `grain` long (except
    // the last), concurrently; returns when all are done. n <= grain runs inline.
    DEGITX_API void parallel_for(std::int64_t n, std::int64_t grain,
                                 FunctionRef<void(std::int64_t begin, std::int64_t end)> fn);

    // Queues `task` to run on a worker. Tasks start in submission order.
    DEGITX_API void submit(Task task);

    // Inside a parallel_for body: 0 on the calling thread, 1..workers() on workers. -1 elsewhere.
    [[nodiscard]] DEGITX_API static int current_thread_index() noexcept;

private:
    struct Job {
        const FunctionRef<void(std::int64_t, std::int64_t)>* fn = nullptr;
        std::int64_t n = 0;
        std::int64_t chunk = 1;
        std::int64_t chunks = 0;
    };

    // control_ packs [epoch:32 | closed:1 | active:31]:
    //   1. a submitter fills job_, then publishes a new epoch with closed = 0 and wakes workers;
    //   2. a worker joins by incrementing `active` while the job is open and its epoch is new;
    //   3. when the submitter has done its share, it sets closed: nobody joins afterwards;
    //   4. the submitter waits until active == 0; the last worker out signals it.
    // A worker touches job_ only between joining and leaving, while the submitter waits.
    static constexpr std::uint64_t kClosedBit = std::uint64_t{1} << 31U;
    static constexpr std::uint64_t kActiveMask = kClosedBit - 1;
    static constexpr std::uint64_t kEpochUnit = std::uint64_t{1} << 32U;

    DEGITX_API void stop_workers() noexcept;
    DEGITX_API void worker_main(int index);
    [[nodiscard]] DEGITX_API bool run_one_task();
    DEGITX_API void wait_for_work(std::uint64_t observed);
    DEGITX_API void run_chunks();
    DEGITX_API void open_job();
    DEGITX_API void close_job_and_wait();
    DEGITX_API void signal_done();

    std::vector<std::thread> workers_;
    std::chrono::steady_clock::duration spin_;

    std::mutex submit_mutex_; // serializes parallel_for
    std::uint32_t epoch_ = 0; // guarded by submit_mutex_
    Job job_;

    std::mutex queue_mutex_;
    RingBuffer<Task> queue_; // guarded by queue_mutex_

    alignas(kDestructiveInterferenceSize) std::atomic<std::uint64_t> control_{kClosedBit};
    alignas(kDestructiveInterferenceSize) std::atomic<std::int64_t> next_chunk_{0};
    alignas(kDestructiveInterferenceSize) std::atomic<std::size_t> queued_{
        0}; // queue_.size(), readable without the lock
    alignas(kDestructiveInterferenceSize) std::atomic<std::int32_t> sleepers_{0};
    std::atomic<bool> stop_{false};

    std::mutex sleep_mutex_; // idle workers wait for a job, a task or stop_
    std::condition_variable sleep_cv_;
    std::mutex done_mutex_; // the submitter waits for workers to leave a job
    std::condition_variable done_cv_;
};

DEGITX_DISABLE_PADDING_WARNING_END

} // namespace degitx::async
