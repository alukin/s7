// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// Device-free check of the PortAudio input-timestamp continuity detector.
#include "../src/timestamp_continuity.hpp"
#include <cassert>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>

namespace {
using s7::audio::detail::TimestampContinuity;
constexpr double rate = 48000;
constexpr std::size_t frames = 64;

// Callback n's timestamp: a straight line plus per-callback pointer jitter
// (up to +-48 frames, as a coarse USB pointer gives), an optional clock
// drift and a lasting shift from callback `at` on. Returns the first
// callback at which the detector fired, or -1.
long first_detection(std::size_t callbacks, double shift_frames = 0, std::size_t at = 0, double drift_ppm = 0) {
    TimestampContinuity check(rate);
    for (std::size_t n = 0; n < callbacks; ++n) {
        const double jitter = (n % 4 == 0 ? 48.0 : n % 4 == 2 ? -48.0 : 0.0);
        const double shift = shift_frames != 0 && n >= at ? shift_frames : 0.0;
        const double ideal = static_cast<double>(n * frames) * (1 + drift_ppm * 1e-6);
        if (check.observe(1000.0 + (ideal + jitter + shift) / rate, frames)) return static_cast<long>(n);
    }
    return -1;
}
} // namespace

int main() {
    // Jitter alone and a 200 ppm drift over 30 minutes never fire.
    assert(first_detection(20000) == -1);
    assert(first_detection(30 * 60 * 48000 / frames, 0, 0, 200) == -1);
    // A lasting shift of one dropped or inserted period fires within two
    // windows, in either direction; a shift below the threshold does not.
    for (const double shift : {64.0, -64.0, 128.0}) {
        const auto at = first_detection(2000, shift, 1000);
        assert(at >= 1000 && at < 1000 + 2 * static_cast<long>(TimestampContinuity::window));
    }
    assert(first_detection(2000, 24.0, 1000) == -1);
    // A shift during the first window only sets the baseline.
    assert(first_detection(2000, 64.0, 5) == -1);
    // Hosts without timestamps give zero or NaN: the check turns itself off.
    for (const double missing : {0.0, std::numeric_limits<double>::quiet_NaN()}) {
        TimestampContinuity check(rate);
        assert(!check.observe(missing, frames) && check.disabled());
        for (std::size_t n = 0; n < 200; ++n) assert(!check.observe(static_cast<double>(n) * 10.0, frames));
    }
    std::cout << "timestamp continuity passed jitter, drift, shift, threshold and missing-time tests\n";
}
