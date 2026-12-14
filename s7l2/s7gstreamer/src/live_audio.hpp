// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
//
// GS-A2 live duplex rules that need no GStreamer or PipeWire: the xrun
// policy, the playback deadline and rate-limited warnings.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace s7gst {

// What a live duplex endpoint does when its continuity check fires: warn and
// keep running (the default), or stop the run.
enum class XrunPolicy { Warn, Fault };

inline XrunPolicy parse_xrun_policy(std::string_view value) {
    if (value == "warn") return XrunPolicy::Warn;
    if (value == "fault") return XrunPolicy::Fault;
    throw std::invalid_argument("GStreamer xrun option must be \"warn\" or \"fault\"");
}

// pipewiresink plays silence, unreported, when its queue is empty at a graph
// cycle; its public interface shows neither its queue nor when it takes a
// buffer. What is visible is each S7 buffer's lead as the sink receives it:
// the S7 frames queued before the buffer minus the frames the sink's clock
// has advanced since the first S7 buffer. Paced by capture on the same clock,
// that lead is steady; its absolute value carries an unobservable startup
// offset (a queued primer, the stream's hand-off cycle). A buffer that came
// too late to fill its cycle shows as a dip below the steady lead, after which
// the lead recovers while the sound is one gap later. LeadMonitor learns the
// lead over the first quarter second (median, and the median absolute
// deviation for jitter) and reports a buffer whose lead falls below that
// baseline by more than the tolerance: max(0.5 ms, a quarter cycle,
// 4 x deviation, the estimated unspent startup reserve). A dip inside that
// reserve can leave data available to the playback cycle.
// Limits: a gap during the learning period is not reported, and a dip
// smaller than the tolerance is not reported even if the true slack was
// smaller still. Owner: the sink's streaming thread; no allocation after
// construction.
class LeadMonitor {
public:
    static constexpr std::size_t max_samples = 1024;
    explicit LeadMonitor(double rate_hz)
        : calibration_frames_(static_cast<std::uint64_t>(rate_hz / 4.0)), floor_(rate_hz / 2000.0) {
        samples_.reserve(max_samples);
    }
    void set_startup_slack(double frames) noexcept { startup_slack_ = std::max(0.0, frames); }
    // lead: S7 frames queued before the buffer minus sink frames since the
    // origin; frames: the buffer's length; quantum: the graph cycle. Returns
    // the dip below the baseline (frames) when it exceeds the tolerance,
    // otherwise 0.
    double observe(double lead, std::uint64_t frames, std::uint64_t quantum) {
        if (!calibrated_) {
            if (samples_.size() < max_samples) samples_.push_back(lead);
            seen_ += frames;
            if (seen_ >= calibration_frames_) calibrate(static_cast<double>(quantum));
            return 0.0;
        }
        const double dip = baseline_ - lead;
        if (dip <= tolerance()) return 0.0;
        // Lost frames shift the lead for the rest of the run: take the new
        // lead as the baseline, so one gap is one report and a growing
        // shortfall is reported again as it grows.
        baseline_ = lead;
        return dip;
    }
    bool calibrated() const noexcept { return calibrated_; }
    double baseline() const noexcept { return baseline_; }
    double tolerance() const noexcept { return std::max(tolerance_, startup_slack_); }

private:
    void calibrate(double quantum) {
        auto median = [](std::vector<double> v) {
            std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
            return v[v.size() / 2];
        };
        baseline_ = median(samples_);
        for (auto& s : samples_) s = std::abs(s - baseline_);
        tolerance_ = std::max({floor_, quantum / 4.0, 4.0 * median(samples_)});
        calibrated_ = true;
    }
    std::uint64_t calibration_frames_, seen_{};
    double floor_, baseline_{}, tolerance_{}, startup_slack_{};
    std::vector<double> samples_;
    bool calibrated_{};
};

// Session state shared by the two endpoints. The quantum is the largest
// capture buffer seen: pipewiresrc delivers one graph cycle per buffer.
struct LiveShared {
    std::atomic<std::uint64_t> quantum{};
    // Frames of the current capture buffer not yet read: when none are left,
    // the graph has processed a whole cycle and its output can be queued.
    std::atomic<std::uint64_t> capture_remaining{};
};

// Counts warning events and prints the 1st, 10th, 100th, ... to stderr, so a
// steady fault cannot flood the log. Owner thread only.
class WarningCounter {
public:
    explicit WarningCounter(std::string what) : what_(std::move(what)) {}
    void add(std::uint64_t frames, const std::string& detail) {
        ++events_;
        frames_ += frames;
        if (events_ == next_) {
            std::fprintf(stderr, "s7gstreamer warning: %s (%s); %llu so far, %llu frames\n", what_.c_str(),
                         detail.c_str(), static_cast<unsigned long long>(events_),
                         static_cast<unsigned long long>(frames_));
            next_ *= 10;
        }
    }
    void summary() const {
        if (events_)
            std::fprintf(stderr, "s7gstreamer warning: %s: %llu events, %llu frames in this run\n", what_.c_str(),
                         static_cast<unsigned long long>(events_), static_cast<unsigned long long>(frames_));
    }
    std::uint64_t events() const noexcept { return events_; }
    std::uint64_t frames() const noexcept { return frames_; }

private:
    std::string what_;
    std::uint64_t events_{}, frames_{}, next_{1};
};

} // namespace s7gst
