// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <chrono>

namespace s7 {
// An explicit stream boundary that sends or receives one sample frame per
// graph step. The hardware owner uses this contract without owning transport.
class PacketBoundary {
public:
    using Deadline = std::chrono::steady_clock::time_point;
    void set_block_deadline(Deadline due) noexcept { block_deadline_ = due; }
    Deadline block_deadline() const noexcept { return block_deadline_; }
    virtual ~PacketBoundary() = default;
    virtual bool sends_frames() const noexcept = 0;
    virtual std::size_t max_packet_frames() const noexcept = 0;
    // Called by the duplex owner at execution start, before arming the device.
    // Reserve stream resources here without advancing model time.
    virtual void prepare_stream() {}
private:
    Deadline block_deadline_{Deadline::max()};
};

// A publisher that can group evaluations from a single device capture read.
// The final evaluation of even a short read must submit its remaining frames.
class CaptureBlockPublisher {
public:
    virtual ~CaptureBlockPublisher() = default;
    virtual void begin_capture_block(std::size_t frames) = 0;
};
} // namespace s7
