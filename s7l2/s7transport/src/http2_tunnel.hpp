// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include "http2_session.hpp"

namespace s7::transport::detail {
// S7 isolates the control and data channels on separate TCP connections.
// An HTTP/2 stream carries the ordinary RFC 6455 frames after admission.
class Http2Tunnel {
public:
    Http2Tunnel(bool client, bool tls, bool allow_control, bool allow_data,
                std::string node, std::string authority = {}, std::string target = {});
    void receive(std::span<const uint8_t> bytes);
    Http2Session::Bytes output() { return session_.output(); }
    Http2Session::Bytes read();
    void write(Http2Session::Bytes bytes, bool end_stream = false);
    bool drained() const { return session_.drained(stream_); }
    bool open() const { return open_; }
    bool refused() const { return refused_; }
    bool ended() const { return ended_; }
    const std::string& path() const { return path_; }
    const std::string& peer_node() const { return peer_node_; }
private:
    void headers(int32_t id, const Http2Session::Headers& headers);
    Http2Session session_;
    bool client_, tls_, allow_control_, allow_data_;
    std::string node_, authority_, path_, peer_node_;
    int32_t stream_{};
    bool open_{}, ended_{}, refused_{};
    Http2Session::Bytes input_;
};
}
