#include <degitx/async/thread_pool.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/cpu_relax.hpp>
#include <degitx/sys/cpu.hpp>
#include <degitx/sys/thread.hpp>

#include <algorithm>
#include <format>
#include <system_error>
#include <utility>

namespace degitx::async {
namespace {

// Set while a thread executes a parallel_for job (as submitter or worker).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local const ThreadPool* t_job_pool = nullptr;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local int t_job_index = -1;

// Chunks per thread: enough for dynamic balancing, few enough to keep atomic traffic low.
constexpr std::int64_t kChunksPerThread = 4;

[[nodiscard]] std::uint32_t epoch_of(std::uint64_t control) noexcept {
    return static_cast<std::uint32_t>(control >> 32U);
}

[[nodiscard]] std::int64_t ceil_div(std::int64_t a, std::int64_t b) noexcept {
    return (a + b - 1) / b;
}

class JobContext {
public:
    JobContext(const ThreadPool* pool, int index) noexcept
        : previous_pool_(std::exchange(t_job_pool, pool)),
          previous_index_(std::exchange(t_job_index, index)) {}
    JobContext(const JobContext&) = delete;
    JobContext& operator=(const JobContext&) = delete;
    JobContext(JobContext&&) = delete;
    JobContext& operator=(JobContext&&) = delete;
    ~JobContext() {
        t_job_pool = previous_pool_;
        t_job_index = previous_index_;
    }

private:
    const ThreadPool* previous_pool_;
    int previous_index_;
};

} // namespace

Result<std::unique_ptr<ThreadPool>> ThreadPool::create(const ThreadPoolOptions& options) {
    std::size_t count = options.workers;
    if (count == 0) {
        const int cpus = sys::cpu_info().logical_cpus;
        count = static_cast<std::size_t>(std::max(cpus - 1, 1));
    }
    auto pool = std::make_unique<ThreadPool>(PrivateTag{}, options);
    pool->workers_.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const int index = static_cast<int>(i) + 1;
        try {
            pool->workers_.emplace_back(
                [raw = pool.get(), index, name = std::format("{}-{}", options.name, index)] {
                    sys::set_current_thread_name(name);
                    raw->worker_main(index);
                });
        } catch (const std::system_error& error) {
            pool->stop_workers();
            return Error{Errc::resource_exhausted,
                         std::format("starting thread pool worker {}: {}", index, error.what())};
        }
    }
    return pool;
}

ThreadPool::ThreadPool(PrivateTag /*tag*/, const ThreadPoolOptions& options)
    : spin_(std::chrono::duration_cast<std::chrono::steady_clock::duration>(options.spin)) {}

ThreadPool::~ThreadPool() {
    stop_workers();
}

void ThreadPool::stop_workers() noexcept {
    {
        const std::lock_guard lock(submit_mutex_);
        stop_.store(true, std::memory_order_seq_cst);
        // A new epoch (still closed) changes the word sleeping workers wait on.
        control_.fetch_add(kEpochUnit, std::memory_order_seq_cst);
        const std::lock_guard sleep_lock(sleep_mutex_);
        sleep_cv_.notify_all();
    }
    for (std::thread& worker : workers_) {
        worker.join();
    }
    workers_.clear();
}

int ThreadPool::current_thread_index() noexcept {
    return t_job_index;
}

void ThreadPool::parallel_for(std::int64_t n, std::int64_t grain,
                              FunctionRef<void(std::int64_t, std::int64_t)> fn) {
    if (n <= 0) {
        return;
    }
    grain = std::max<std::int64_t>(grain, 1);
    if (workers_.empty() || n <= grain || t_job_pool == this) {
        const JobContext context(this, t_job_pool == this ? t_job_index : 0);
        fn(0, n); // too small to split, or nested in a body of this pool: inline
        return;
    }

    const std::lock_guard lock(submit_mutex_);
    const std::int64_t chunk =
        std::max(grain, ceil_div(n, static_cast<std::int64_t>(concurrency()) * kChunksPerThread));
    job_ = Job{.fn = &fn, .n = n, .chunk = chunk, .chunks = ceil_div(n, chunk)};
    next_chunk_.store(0, std::memory_order_relaxed);

    open_job();
    {
        const JobContext context(this, 0);
        run_chunks();
    }
    close_job_and_wait();
}

void ThreadPool::submit(Task task) {
    DEGITX_CHECK_MSG(static_cast<bool>(task), "ThreadPool::submit: empty task");
    {
        const std::lock_guard lock(queue_mutex_);
        queue_.push_back(std::move(task));
        queued_.fetch_add(1, std::memory_order_seq_cst);
    }
    // Pairs with the sleepers_ increment in wait_for_work(): either this sees the sleeper and
    // notifies it, or the sleeper's predicate (checked under sleep_mutex_) sees the task.
    if (sleepers_.load(std::memory_order_seq_cst) > 0) {
        const std::lock_guard lock(sleep_mutex_);
        sleep_cv_.notify_one();
    }
}

void ThreadPool::open_job() {
    epoch_ = epoch_ + 1 == 0 ? 1 : epoch_ + 1; // 0 is never published: workers start at 0
    control_.store(std::uint64_t{epoch_} << 32U, std::memory_order_seq_cst);
    if (sleepers_.load(std::memory_order_seq_cst) > 0) {
        const std::lock_guard lock(sleep_mutex_);
        sleep_cv_.notify_all();
    }
}

void ThreadPool::close_job_and_wait() {
    const std::uint64_t value = control_.fetch_or(kClosedBit, std::memory_order_acq_rel);
    if ((value & kActiveMask) == 0) {
        return;
    }
    const auto finished = [&] {
        return (control_.load(std::memory_order_acquire) & kActiveMask) == 0;
    };
    const auto deadline = std::chrono::steady_clock::now() + spin_;
    for (unsigned spins = 0; !finished(); ++spins) {
        if ((spins & 63U) == 63U && std::chrono::steady_clock::now() >= deadline) {
            // signal_done() notifies under done_mutex_ after the change, so this cannot miss it.
            std::unique_lock done_lock(done_mutex_);
            done_cv_.wait(done_lock, finished);
            return;
        }
        cpu_relax();
    }
}

void ThreadPool::signal_done() {
    const std::lock_guard lock(done_mutex_);
    done_cv_.notify_all();
}

void ThreadPool::worker_main(int index) {
    std::uint32_t seen_epoch = 0;
    for (;;) {
        std::uint64_t value = control_.load(std::memory_order_acquire);
        if ((value & kClosedBit) == 0 && epoch_of(value) != seen_epoch) {
            if (control_.compare_exchange_weak(value, value + 1, std::memory_order_acquire,
                                               std::memory_order_relaxed)) {
                seen_epoch = epoch_of(value);
                {
                    const JobContext context(this, index);
                    run_chunks();
                }
                const std::uint64_t after = control_.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if ((after & kClosedBit) != 0 && (after & kActiveMask) == 0) {
                    signal_done();
                }
            }
            continue;
        }
        if (run_one_task()) {
            continue;
        }
        // Only with the queue drained: shutdown runs every submitted task first.
        if (stop_.load(std::memory_order_acquire)) {
            return;
        }
        wait_for_work(value);
    }
}

bool ThreadPool::run_one_task() {
    if (queued_.load(std::memory_order_acquire) == 0) {
        return false;
    }
    Task task;
    {
        const std::lock_guard lock(queue_mutex_);
        if (queue_.empty()) {
            return false;
        }
        task = std::move(queue_.front());
        queue_.pop_front();
        queued_.fetch_sub(1, std::memory_order_relaxed);
    }
    task();
    return true;
}

void ThreadPool::wait_for_work(std::uint64_t observed) {
    const auto has_work = [&](std::memory_order order) {
        return control_.load(order) != observed || queued_.load(order) != 0 || stop_.load(order);
    };
    const auto deadline = std::chrono::steady_clock::now() + spin_;
    for (unsigned spins = 0; !has_work(std::memory_order_relaxed); ++spins) {
        if ((spins & 63U) == 63U && std::chrono::steady_clock::now() >= deadline) {
            sleepers_.fetch_add(1, std::memory_order_seq_cst);
            {
                std::unique_lock lock(sleep_mutex_);
                sleep_cv_.wait(lock, [&] { return has_work(std::memory_order_seq_cst); });
            }
            sleepers_.fetch_sub(1, std::memory_order_relaxed);
            return;
        }
        cpu_relax();
    }
}

void ThreadPool::run_chunks() {
    const FunctionRef<void(std::int64_t, std::int64_t)>& fn = *job_.fn;
    for (;;) {
        const std::int64_t chunk = next_chunk_.fetch_add(1, std::memory_order_relaxed);
        if (chunk >= job_.chunks) {
            return;
        }
        const std::int64_t begin = chunk * job_.chunk;
        fn(begin, std::min(job_.n, begin + job_.chunk));
    }
}

} // namespace degitx::async
