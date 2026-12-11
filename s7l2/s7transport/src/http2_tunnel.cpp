// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "http2_tunnel.hpp"
#include <stdexcept>
#include <utility>

namespace s7::transport::detail {
Http2Tunnel::Http2Tunnel(bool client, bool tls, bool allow_control, bool allow_data,
                         std::string node, std::string authority, std::string target)
    : session_(client), client_(client), tls_(tls), allow_control_(allow_control), allow_data_(allow_data),
      node_(std::move(node)), authority_(std::move(authority)), path_(std::move(target)) {}

void Http2Tunnel::headers(int32_t id, const Http2Session::Headers& h)
{
    auto field = [&](const char* name) -> std::string_view {
        const auto it = h.find(name);
        return it == h.end() ? std::string_view{} : it->second;
    };
    if (client_) {
        const auto status = field(":status");
        if (id != stream_ || open_ || status.size() != 3 || status.front() != '2' ||
            h.contains("sec-websocket-accept") || h.contains("sec-websocket-extensions") ||
            h.contains("sec-websocket-protocol"))
            throw std::runtime_error("HTTP/2 WebSocket CONNECT refused");
    } else {
        if (stream_ || field(":method") != "CONNECT" || field(":protocol") != "websocket" ||
            h.contains("sec-websocket-key") || field("sec-websocket-version") != "13" || field(":authority").empty() ||
            field(":scheme") != (tls_ ? "https" : "http")) {
            if (!stream_) refused_ = true;
            session_.respond(id, 400, {});
            return;
        }
        path_ = field(":path");
        if (!(allow_control_ && path_.ends_with("/control")) && !(allow_data_ && path_.ends_with("/data"))) {
            refused_ = true;
            session_.respond(id, 404, {});
            return;
        }
        stream_ = id;
        session_.respond(id, 200, node_);
    }
    peer_node_ = field("s7-node");
    open_ = true;
}

void Http2Tunnel::receive(std::span<const uint8_t> bytes)
{
    session_.receive(bytes);
    using E = Http2Session::Event;
    for (auto& e : session_.events()) {
        if (e.kind == E::Settings && client_ && !stream_)
            stream_ = session_.connect(authority_, path_, tls_, node_);
        else if (e.kind == E::HeadersReceived) headers(e.stream, e.headers);
        else if (e.kind == E::Data && e.stream == stream_ && open_)
            input_.insert(input_.end(), e.data.begin(), e.data.end());
        else if (e.kind == E::GoAway || (e.kind == E::End && e.stream == stream_)) ended_ = true;
    }
}

Http2Session::Bytes Http2Tunnel::read() { return std::exchange(input_, {}); }
void Http2Tunnel::write(Http2Session::Bytes bytes, bool end_stream)
{
    if (!open_ || (ended_ && !end_stream)) throw std::runtime_error("HTTP/2 stream closed");
    session_.write(stream_, std::move(bytes), end_stream);
}
}
