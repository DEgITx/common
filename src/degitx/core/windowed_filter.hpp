#pragma once

// WindowedFilter: the best sample of the last `window` of time, in O(1) time and space.
//
// "The highest delivery rate in the last 10 round trips", "the lowest RTT in the last 10
// seconds": the estimators of BBR congestion control, and of anything that wants a recent peak
// or floor without the noise of single samples and without storing them all. WindowedMax and
// WindowedMin are the two instances.
//
// The algorithm is Kathleen Nichols' windowed min/max (used by BBR): besides the best sample it
// keeps the best of the later parts of the window, so when the best one ages out a replacement is
// at hand. The answer is exact while samples keep arriving; when the best sample expires it is
// replaced by the second-best of the window (a slightly older sample may be lost between quarter
// and half windows, which is the bounded imprecision that buys O(1)). Written from the published
// description of the algorithm.
//
// Time is anything with a difference that compares with `window`: a steady_clock time_point
// with a duration window, or a round-trip counter with an integer window. Samples must come in
// non-decreasing time. Not thread-safe.

#include <degitx/core/assert.hpp>

#include <array>
#include <chrono>
#include <functional>
#include <utility>

namespace degitx {

// Compare(a, b): whether sample a is better than sample b.
template <class T, class Compare, class Time = std::chrono::steady_clock::time_point>
class WindowedFilter {
public:
    using Duration = decltype(std::declval<Time>() - std::declval<Time>());

    explicit WindowedFilter(Duration window, Compare compare = Compare())
        : window_(window), compare_(std::move(compare)) {}

    // Adds a sample taken at `now`.
    void update(const T& sample, Time now) {
        // A new best, or everything is too old: the sample starts over.
        if (!has_value_ || !compare_(best_[0].value, sample) || now - best_[2].time > window_) {
            reset(sample, now);
            return;
        }
        if (!compare_(best_[1].value, sample)) {
            best_[1] = best_[2] = {sample, now};
        } else if (!compare_(best_[2].value, sample)) {
            best_[2] = {sample, now};
        }

        // The best expired: promote the later ones (twice, if the second expired too).
        if (now - best_[0].time > window_) {
            best_[0] = best_[1];
            best_[1] = best_[2];
            best_[2] = {sample, now};
            if (now - best_[0].time > window_) {
                best_[0] = best_[1];
                best_[1] = best_[2];
            }
            return;
        }
        // The second-best is still the best itself after a quarter window: take a newer one,
        // so a fresh candidate is ready when the best expires. Likewise the third after half.
        if (same(best_[1], best_[0]) && now - best_[1].time > window_ / 4) {
            best_[1] = best_[2] = {sample, now};
            return;
        }
        if (same(best_[2], best_[1]) && now - best_[2].time > window_ / 2) {
            best_[2] = {sample, now};
        }
    }

    // Forgets every sample and starts from this one.
    void reset(const T& sample, Time now) {
        best_[0] = best_[1] = best_[2] = {sample, now};
        has_value_ = true;
    }
    void reset() noexcept { has_value_ = false; }

    [[nodiscard]] bool has_value() const noexcept { return has_value_; }
    // The best sample of the window; requires has_value().
    [[nodiscard]] const T& best() const noexcept {
        DEGITX_ASSERT(has_value_);
        return best_[0].value;
    }
    [[nodiscard]] Duration window() const noexcept { return window_; }
    void set_window(Duration window) noexcept { window_ = window; }

private:
    struct Estimate {
        T value{};
        Time time{};
    };

    // Whether two estimates are the same sample (equal value, same time).
    [[nodiscard]] bool same(const Estimate& a, const Estimate& b) const {
        return a.time == b.time && !compare_(a.value, b.value) && !compare_(b.value, a.value);
    }

    Duration window_;
    Compare compare_;
    std::array<Estimate, 3> best_{};
    bool has_value_ = false;
};

template <class T, class Time = std::chrono::steady_clock::time_point>
using WindowedMax = WindowedFilter<T, std::greater<T>, Time>;

template <class T, class Time = std::chrono::steady_clock::time_point>
using WindowedMin = WindowedFilter<T, std::less<T>, Time>;

} // namespace degitx
