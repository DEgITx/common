#include <degitx/core/assert.hpp>
#include <degitx/metrics/metric.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace degitx::metrics {

bool valid_buckets(std::span<const double> bounds) noexcept {
    for (std::size_t i = 0; i < bounds.size(); ++i) {
        if (!std::isfinite(bounds[i]) || (i > 0 && !(bounds[i - 1] < bounds[i]))) {
            return false;
        }
    }
    return true;
}

std::vector<double> linear_buckets(double start, double width, std::size_t count) {
    DEGITX_CHECK_MSG(width > 0 && count > 0, "linear_buckets: width {} and count {}", width, count);
    std::vector<double> bounds;
    bounds.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        // Multiplying (not adding repeatedly) keeps rounding errors from accumulating.
        bounds.push_back(start + (static_cast<double>(i) * width));
    }
    DEGITX_CHECK_MSG(valid_buckets(bounds), "linear_buckets: bounds overflow or collapse");
    return bounds;
}

std::vector<double> exponential_buckets(double start, double factor, std::size_t count) {
    DEGITX_CHECK_MSG(start > 0 && factor > 1 && count > 0,
                     "exponential_buckets: start {}, factor {} and count {}", start, factor, count);
    std::vector<double> bounds;
    bounds.reserve(count);
    double bound = start;
    for (std::size_t i = 0; i < count; ++i) {
        bounds.push_back(bound);
        bound *= factor;
    }
    DEGITX_CHECK_MSG(valid_buckets(bounds), "exponential_buckets: bounds overflow");
    return bounds;
}

Histogram::Histogram(std::span<const double> bounds)
    : bounds_(bounds.begin(), bounds.end()),
      counts_(std::make_unique<std::atomic<std::uint64_t>[]>(bounds.size() + 1)) {
    DEGITX_CHECK_MSG(valid_buckets(bounds_),
                     "histogram bounds must be finite and strictly increasing");
}

Histogram::~Histogram() = default;

void Histogram::observe(double value) noexcept {
    if (std::isnan(value)) {
        return;
    }
    // The first bound >= value: "le" buckets. Past the last bound it is the +Inf bucket.
    const auto bucket =
        static_cast<std::size_t>(std::ranges::lower_bound(bounds_, value) - bounds_.begin());
    counts_[bucket].fetch_add(1, std::memory_order_relaxed);
    double sum = sum_.load(std::memory_order_relaxed);
    while (!sum_.compare_exchange_weak(sum, sum + value, std::memory_order_relaxed)) {
    }
}

HistogramSnapshot Histogram::snapshot() const {
    HistogramSnapshot result;
    result.cumulative.resize(bounds_.size() + 1);
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < result.cumulative.size(); ++i) {
        total += counts_[i].load(std::memory_order_relaxed);
        result.cumulative[i] = total;
    }
    result.count = total;
    result.sum = sum_.load(std::memory_order_relaxed);
    return result;
}

} // namespace degitx::metrics
