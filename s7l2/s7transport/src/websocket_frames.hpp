// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace s7::transport::detail {
struct WsMessage {
    uint8_t opcode;
    std::vector<uint8_t> payload;
};
auto ws_frame(bool client, uint8_t opcode, std::span<const uint8_t> data) -> std::vector<uint8_t>;

class FrameDecoder {
public:
    FrameDecoder(bool client, size_t limit) : client_(client), limit_(limit) {}
    void append(std::span<const uint8_t> bytes);
    auto next() -> std::optional<WsMessage>;

private:
    bool client_;
    size_t limit_;
    size_t pos_{};
    std::vector<uint8_t> input_;
    std::optional<WsMessage> fragmented_;
};
}
