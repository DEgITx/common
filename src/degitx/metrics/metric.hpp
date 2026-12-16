#pragma once

// Metric values: Counter, Gauge and Histogram.
//
//   metrics::Counter& requests = registry.counter("dx_requests_total", "Requests served.");
//   requests.inc();
//   metrics::Histogram& latency =
//       registry.histogram("dx_request_seconds", "Request latency.", metrics::kDefaultBuckets);
//   latency.observe(stopwatch.elapsed());              // any std::chrono duration, in seconds
//
// Metrics usually live in a Registry (registry.hpp), which names them and exposes them; they can
// also be used on their own. Updates are lock-free relaxed atomic operations: a counter
// increment is one atomic add, a histogram observation a bucket search and two atomic updates.
// There is no sharding per thread: a metric updated by many threads at once shares one cache
// line between them (see docs/components/metrics.md for the measured cost).
//
// Thread-safety: every operation of every metric is thread-safe. Reads are not ordered against
// other memory, and a histogram's sum may lag its counts by the observations in progress.

#include <degitx/core/export.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace degitx::metrics {

// A count that only goes up: requests, bytes, errors. An unsigned 64-bit integer, so an
// increment is exact and costs one atomic add; it wraps after 2^64, which a scraper reads as a
// counter reset. For a fractional total (seconds of CPU) use a Gauge.
class Counter {
public:
    Counter() noexcept = default;
    Counter(const Counter&) = delete;
    Counter& operator=(const Counter&) = delete;
    Counter(Counter&&) = delete;
    Counter& operator=(Counter&&) = delete;
    ~Counter() = default;

    void inc(std::uint64_t amount = 1) noexcept {
        value_.fetch_add(amount, std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t value() const noexcept {
        return value_.load(std::memory_order_relaxed);
    }

private:
    std::atomic<std::uint64_t> value_{0};
};

// A value that goes up and down: connections, queue length, memory in use, a temperature.
// A double, as in Prometheus; add() is a compare-and-swap loop.
class Gauge {
public:
    Gauge() noexcept = default;
    Gauge(const Gauge&) = delete;
    Gauge& operator=(const Gauge&) = delete;
    Gauge(Gauge&&) = delete;
    Gauge& operator=(Gauge&&) = delete;
    ~Gauge() = default;

    void set(double value) noexcept { value_.store(value, std::memory_order_relaxed); }

    void add(double amount) noexcept {
        double current = value_.load(std::memory_order_relaxed);
        // compare_exchange compares bit patterns, so the loop also ends for a NaN value.
        while (
            !value_.compare_exchange_weak(current, current + amount, std::memory_order_relaxed)) {
        }
    }
    void sub(double amount) noexcept { add(-amount); }
    void inc() noexcept { add(1.0); }
    void dec() noexcept { add(-1.0); }

    [[nodiscard]] double value() const noexcept { return value_.load(std::memory_order_relaxed); }

private:
    std::atomic<double> value_{0.0};
};

// Upper bounds in seconds from 5 ms to 10 s: the Prometheus default, good for request latency.
inline constexpr std::array<double, 11> kDefaultBuckets{0.005, 0.01, 0.025, 0.05, 0.1, 0.25,
                                                        0.5,   1.0,  2.5,   5.0,  10.0};

// True if `bounds` can be histogram buckets: every bound finite and greater than the one before.
// An empty list is valid (only the implicit +Inf bucket).
[[nodiscard]] DEGITX_API bool valid_buckets(std::span<const double> bounds) noexcept;

// `count` bounds: start, start + width, start + 2 * width, ... `width` > 0 and `count` > 0, and
// all bounds must be finite; DEGITX_CHECK otherwise (bucket layouts are written in code).
[[nodiscard]] DEGITX_API std::vector<double> linear_buckets(double start, double width,
                                                            std::size_t count);

// `count` bounds: start, start * factor, start * factor^2, ... `start` > 0, `factor` > 1 and
// `count` > 0, and all bounds must be finite; DEGITX_CHECK otherwise.
[[nodiscard]] DEGITX_API std::vector<double> exponential_buckets(double start, double factor,
                                                                 std::size_t count);

// The state of a histogram at one moment.
struct HistogramSnapshot {
    // cumulative[i] is the number of observations <= bounds[i]; the last element, one past the
    // bounds, is the +Inf bucket and equals count.
    std::vector<std::uint64_t> cumulative;
    std::uint64_t count = 0;
    double sum = 0.0;
};

// Counts observations in buckets with fixed upper bounds (Prometheus "le": a value equal to a
// bound falls into that bucket) plus an implicit +Inf bucket, and keeps their sum. Bounds are
// fixed at construction; NaN observations are ignored, so the sum stays a number.
class Histogram {
public:
    // Copies `bounds`, which must be valid (valid_buckets); DEGITX_CHECK otherwise.
    DEGITX_API explicit Histogram(std::span<const double> bounds = kDefaultBuckets);
    Histogram(const Histogram&) = delete;
    Histogram& operator=(const Histogram&) = delete;
    Histogram(Histogram&&) = delete;
    Histogram& operator=(Histogram&&) = delete;
    DEGITX_API ~Histogram();

    DEGITX_API void observe(double value) noexcept;

    // A duration, observed in seconds: latency.observe(stopwatch.elapsed()).
    template <class Rep, class Period>
    void observe(std::chrono::duration<Rep, Period> elapsed) noexcept {
        observe(std::chrono::duration<double>(elapsed).count());
    }

    [[nodiscard]] std::span<const double> bounds() const noexcept { return bounds_; }

    // Bucket counts are read one by one while other threads may observe, so the snapshot is
    // not one instant, but it is always consistent with itself: cumulative counts never
    // decrease and count is the +Inf bucket.
    [[nodiscard]] DEGITX_API HistogramSnapshot snapshot() const;

private:
    std::vector<double> bounds_;
    // bounds_.size() + 1 per-bucket (not cumulative) counts; the last one is +Inf.
    std::unique_ptr<std::atomic<std::uint64_t>[]> counts_;
    std::atomic<double> sum_{0.0};
};

} // namespace degitx::metrics
