// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <s7/transport.hpp>
#include <algorithm>
#include <deque>

namespace s7::transport::detail {
using WriteBytes = std::vector<std::uint8_t>;

struct SocketWrite {
    std::shared_ptr<const WriteBytes> bytes;
    bool binary;
    std::uint32_t ack_alias{}; // zero for ordinary writes
    std::optional<FrameTraceEvent> trace{};
};

// The front stays queued until async_write completes. A blocked stream keeps
// its cumulative position in the consumer; take_ack samples it only when the
// FIFO can accept it. This also preserves the scalar consumer's ACK timer.
template<class TakeAck>
bool queue_consumption_ack(std::deque<SocketWrite>& writes, std::size_t limit,
                           std::uint32_t alias, TakeAck take_ack)
{
    if (writes.size() >= limit ||
        std::ranges::any_of(writes, [alias](const auto& write) { return write.ack_alias == alias; }))
        return false;
    const auto ack = take_ack();
    if (!ack) return false;
    const auto bytes = wire::encode_control_message(*ack);
    writes.push_back({std::make_shared<const WriteBytes>(bytes.begin(), bytes.end()), true, alias});
    return true;
}
} // namespace s7::transport::detail
