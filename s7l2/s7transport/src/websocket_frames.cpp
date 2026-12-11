// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "websocket_frames.hpp"

#include <openssl/rand.h>
#include <boost/beast/websocket/detail/utf8_checker.hpp>
#include <array>
#include <stdexcept>
#include <utility>

namespace s7::transport::detail {

auto ws_frame(bool client, uint8_t opcode, std::span<const uint8_t> data) -> std::vector<uint8_t>
{
    std::vector<uint8_t> frame;
    frame.reserve(data.size() + 14);
    frame.push_back(static_cast<uint8_t>(0x80 | opcode));
    const auto length = static_cast<uint64_t>(data.size());
    const auto code = length < 126 ? length : length <= 65535 ? 126u : 127u;
    frame.push_back(static_cast<uint8_t>((client ? 0x80 : 0) | code));
    const int extension = code == 126 ? 2 : code == 127 ? 8 : 0;
    for (int i = extension; i > 0; --i) frame.push_back(static_cast<uint8_t>(length >> (8 * (i - 1))));
    std::array<uint8_t, 4> mask{};
    if (client) {
        if (RAND_bytes(mask.data(), 4) != 1) throw std::runtime_error("WebSocket mask generation failed.");
        frame.insert(frame.end(), mask.begin(), mask.end());
    }
    const auto start = frame.size();
    frame.insert(frame.end(), data.begin(), data.end());
    if (client) for (size_t i = 0; i < data.size(); ++i) frame[start + i] ^= mask[i % 4];
    return frame;
}

void FrameDecoder::append(std::span<const uint8_t> bytes)
{
    if (pos_) {
        input_.erase(input_.begin(), input_.begin() + static_cast<std::ptrdiff_t>(pos_));
        pos_ = 0;
    }
    input_.insert(input_.end(), bytes.begin(), bytes.end());
}

auto FrameDecoder::next() -> std::optional<WsMessage>
{
    for (;;) {
        auto bytes = std::span(input_).subspan(pos_);
        if (bytes.size() < 2) return {};
        const uint8_t opcode = bytes[0] & 0x0f;
        const bool final = (bytes[0] & 0x80) != 0;
        const bool masked = (bytes[1] & 0x80) != 0;
        if ((bytes[0] & 0x70) || masked == client_ || (opcode >= 3 && opcode < 8) || opcode > 10)
            throw std::runtime_error("Invalid WebSocket frame header.");
        uint64_t length = bytes[1] & 0x7f;
        size_t offset = 2;
        if (length >= 126) {
            const auto extended = length == 126 ? 2u : 8u;
            if (bytes.size() < offset + extended) return {};
            length = 0;
            for (size_t i = 0; i < extended; ++i) length = (length << 8) | bytes[offset++];
            if (length < 126 || (extended == 8 && (length <= 65535 || length >> 63)))
                throw std::runtime_error("Invalid WebSocket payload length.");
        }
        if (opcode >= 8 && (!final || length > 125 || (opcode == 8 && length == 1)))
            throw std::runtime_error("Invalid WebSocket control frame.");
        if (opcode < 8 && ((opcode == 0) != fragmented_.has_value()))
            throw std::runtime_error("Invalid WebSocket continuation.");
        const size_t previous = opcode == 0 ? fragmented_->payload.size() : 0;
        if (length > limit_ - previous) throw std::runtime_error("WebSocket message exceeds receive limit.");
        const auto mask_offset = offset;
        if (masked) offset += 4;
        if (bytes.size() < offset || length > bytes.size() - offset) return {};
        auto payload = bytes.subspan(offset, static_cast<size_t>(length));
        if (masked) for (size_t i = 0; i < payload.size(); ++i) payload[i] ^= bytes[mask_offset + i % 4];
        pos_ += offset + payload.size();
        if (opcode >= 8) return WsMessage{opcode, {payload.begin(), payload.end()}};
        if (opcode != 0) fragmented_.emplace(WsMessage{opcode, {}});
        fragmented_->payload.insert(fragmented_->payload.end(), payload.begin(), payload.end());
        if (final) {
            if (fragmented_->opcode == 1) {
                boost::beast::websocket::detail::utf8_checker utf8;
                if (!utf8.write(fragmented_->payload.data(), fragmented_->payload.size()) || !utf8.finish())
                    throw std::runtime_error("Invalid WebSocket UTF-8.");
            }
            return std::exchange(fragmented_, {});
        }
    }
}
}
