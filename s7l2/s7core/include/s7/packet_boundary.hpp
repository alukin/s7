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
    void set_receive_deadline(Deadline due) noexcept { receive_deadline_ = due; }
    Deadline receive_deadline() const noexcept { return receive_deadline_; }
    virtual ~PacketBoundary() = default;
    virtual bool sends_frames() const noexcept = 0;
    virtual std::size_t max_packet_frames() const noexcept = 0;
private:
    Deadline receive_deadline_{Deadline::max()};
};
} // namespace s7
