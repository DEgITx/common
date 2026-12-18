#pragma once

// RateMeter: how much per second over the last few seconds, from amounts added at any time.
//
// For "current speed" displays and limits: bytes received per second over the last 5 seconds,
// requests per second of a source. Amounts go into time buckets (window / bucket_count wide); the
// rate is what the buckets of the last window hold, divided by the time they cover. It drops to
// zero after a window without traffic, unlike an average of per-event rates, and a burst counts
// for exactly one window. Memory is one counter per bucket, fixed at construction.
//
// Until a whole window has passed since the first add() (or reset()), the rate is taken over
// the time elapsed since then, but over at least one bucket, so the first sample does not read
// as an infinite rate.
//
// Time is a std::chrono time_point (steady_clock by default; a test clock works too), and
// must not go backwards between calls (an earlier time counts as the latest one seen). Not
// thread-safe.

#include <degitx/core/assert.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace degitx {

template <class Time = std::chrono::steady_clock::time_point>
class BasicRateMeter {
public:
    using Duration = typename Time::duration;

    // `window` > 0 split into `bucket_count` >= 1 buckets (checked); the window is rounded down
    // to a whole number of buckets of at least one tick each.
    explicit BasicRateMeter(Duration window = std::chrono::seconds(5),
                            std::size_t bucket_count = 10)
        : bucket_width_(window / static_cast<typename Duration::rep>(bucket_count)),
          counts_(bucket_count, 0) {
        DEGITX_CHECK_MSG(bucket_count >= 1, "RateMeter: no buckets");
        DEGITX_CHECK_MSG(bucket_width_ > Duration::zero(),
                         "RateMeter: the window must be at least one tick per bucket");
    }

    // Counts `amount` at time `now`.
    void add(std::uint64_t amount, Time now) {
        if (!started_) {
            started_ = true;
            origin_ = now;
            current_ = 0;
        }
        advance(bucket_of(now));
        counts_[static_cast<std::size_t>(current_ % static_cast<std::int64_t>(bucket_count()))] +=
            amount;
        total_ += amount;
    }

    // Amount per second over the window that ends at `now`.
    [[nodiscard]] double rate(Time now) const {
        if (!started_) {
            return 0.0;
        }
        const std::int64_t bucket = (std::max)(bucket_of(now), current_);
        const auto buckets = static_cast<std::int64_t>(bucket_count());
        std::uint64_t sum = 0;
        // Buckets (bucket - buckets, bucket] are the window; the stored ones are
        // (current_ - buckets, current_], and none is numbered below 0.
        const std::int64_t first =
            (std::max)((std::max)(current_, bucket) - buckets + 1, std::int64_t{0});
        for (std::int64_t b = first; b <= current_; ++b) {
            sum += counts_[static_cast<std::size_t>(b % buckets)];
        }
        // The window covers the full buckets before `bucket` and the elapsed part of `bucket`,
        // but no more than the time since the meter started, and no less than one bucket.
        const Duration elapsed_in_bucket =
            (now > origin_ ? now - origin_ : Duration::zero()) - (bucket_width_ * bucket);
        Duration span =
            (bucket_width_ * (buckets - 1)) + (std::max)(elapsed_in_bucket, Duration::zero());
        span = (std::min)(span, now > origin_ ? now - origin_ : Duration::zero());
        span = (std::max)(span, bucket_width_);
        return static_cast<double>(sum) /
               std::chrono::duration_cast<std::chrono::duration<double>>(span).count();
    }

    // Everything added since construction or reset().
    [[nodiscard]] std::uint64_t total() const noexcept { return total_; }
    [[nodiscard]] Duration window() const noexcept {
        return bucket_width_ * static_cast<typename Duration::rep>(bucket_count());
    }

    // Forgets every amount; the next add() starts a new window.
    void reset() noexcept {
        std::ranges::fill(counts_, 0);
        total_ = 0;
        started_ = false;
        current_ = 0;
    }

private:
    [[nodiscard]] std::size_t bucket_count() const noexcept { return counts_.size(); }

    // The bucket number of `now`, counted from the first add().
    [[nodiscard]] std::int64_t bucket_of(Time now) const noexcept {
        if (now <= origin_) {
            return 0;
        }
        return static_cast<std::int64_t>((now - origin_) / bucket_width_);
    }

    // Moves the current bucket forward to `bucket`, clearing the buckets skipped over.
    void advance(std::int64_t bucket) noexcept {
        if (bucket <= current_) {
            return;
        }
        const auto buckets = static_cast<std::int64_t>(bucket_count());
        if (bucket - current_ >= buckets) {
            std::ranges::fill(counts_, 0);
        } else {
            for (std::int64_t b = current_ + 1; b <= bucket; ++b) {
                counts_[static_cast<std::size_t>(b % buckets)] = 0;
            }
        }
        current_ = bucket;
    }

    Duration bucket_width_;
    std::vector<std::uint64_t> counts_;
    std::uint64_t total_ = 0;
    Time origin_{};
    std::int64_t current_ = 0; // bucket number of the newest stored amounts
    bool started_ = false;
};

using RateMeter = BasicRateMeter<>;

} // namespace degitx
