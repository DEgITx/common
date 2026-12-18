#pragma once

// Ewma: an exponentially weighted moving average of a stream of samples.
//
// "The recent value, smoothed": transfer speed per tick, response time per request, queue depth
// per poll. Each sample moves the average by `weight` of the distance to it, so old samples fade
// geometrically and no history is stored. A weight of 1/8 follows a step change to 63% in about
// 8 samples and to 95% in about 23; TCP's smoothed RTT (RFC 6298) uses 1/8.
//
// The first sample is taken as is (no warm-up from zero). For samples that arrive at irregular
// times, where the fading should follow time rather than the sample count, see
// RateMeter (<degitx/core/rate_meter.hpp>) for rates or use a per-tick sample. Not thread-safe.

#include <degitx/core/assert.hpp>

namespace degitx {

class Ewma {
public:
    // `weight` of a new sample, in (0, 1] (checked).
    constexpr explicit Ewma(double weight) noexcept : weight_(weight) {
        DEGITX_CHECK_MSG(weight > 0.0 && weight <= 1.0, "Ewma: weight {} outside (0, 1]", weight);
    }

    void add(double sample) noexcept {
        if (has_value_) {
            value_ += (sample - value_) * weight_;
        } else {
            value_ = sample;
            has_value_ = true;
        }
    }

    // The average, or 0 before the first sample.
    [[nodiscard]] constexpr double value() const noexcept { return value_; }
    [[nodiscard]] constexpr bool has_value() const noexcept { return has_value_; }
    [[nodiscard]] constexpr double weight() const noexcept { return weight_; }

    // Forgets every sample.
    void reset() noexcept {
        value_ = 0.0;
        has_value_ = false;
    }

private:
    double weight_;
    double value_ = 0.0;
    bool has_value_ = false;
};

} // namespace degitx
