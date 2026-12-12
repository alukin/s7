#pragma once
// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace s7::audio::detail {

// Watches one direction's buffer timestamps for a lasting shift against the
// frame count: a dropped or inserted period that the host did not flag.
// Each callback's time is compared with the straight line the frame count
// predicts; the median of each window of callbacks absorbs per-callback
// jitter (device pointers can move in coarse steps), and a change between
// neighbouring windows beyond the threshold is a discontinuity. Clock drift
// between the timestamp clock and the device is negligible across one window.
// Callback-safe: no allocation, no locks.
class TimestampContinuity {
public:
    static constexpr std::size_t window = 32;
    static constexpr double threshold_frames = 32.0;

    explicit TimestampContinuity(double rate_hz) noexcept : rate_hz_(rate_hz) {}

    // time: the host timestamp (seconds) of the first frame of this
    // callback's buffer; frames: its length. Returns true once, when a
    // lasting shift is detected. A zero or non-finite timestamp means the
    // host provides none: the check is off for the rest of the stream.
    bool observe(double time, std::size_t frames) noexcept {
        if (disabled_) return false;
        if (!std::isfinite(time) || time == 0.0) {
            disabled_ = true;
            return false;
        }
        const double position = time * rate_hz_;
        if (!started_) {
            origin_ = position;
            started_ = true;
        }
        // Residual in frames: where the timestamp puts this buffer relative to
        // where the frame count puts it.
        samples_[filled_++] = (position - origin_) - static_cast<double>(frame_);
        frame_ += frames;
        if (filled_ < window) return false;
        filled_ = 0;
        auto sorted = samples_;
        std::nth_element(sorted.begin(), sorted.begin() + window / 2, sorted.end());
        const double median = sorted[window / 2];
        const bool shifted = have_previous_ && std::abs(median - previous_) > threshold_frames;
        previous_ = median;
        have_previous_ = true;
        return shifted;
    }
    bool disabled() const noexcept { return disabled_; }

private:
    double rate_hz_;
    double origin_{}, previous_{};
    std::uint64_t frame_{};
    std::array<double, window> samples_{};
    std::size_t filled_{};
    bool started_{}, have_previous_{}, disabled_{};
};

} // namespace s7::audio::detail
