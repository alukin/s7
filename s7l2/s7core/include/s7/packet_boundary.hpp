// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>

namespace s7 {
// An explicit stream boundary that sends or receives one sample frame per
// graph step. The hardware owner uses this contract without owning transport.
class PacketBoundary {
public:
    virtual ~PacketBoundary() = default;
    virtual bool sends_frames() const noexcept = 0;
    virtual std::size_t max_packet_frames() const noexcept = 0;
};
} // namespace s7
