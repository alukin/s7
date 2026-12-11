// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include <nghttp2/nghttp2.h>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace s7::transport::detail {

// Socket-independent RFC 8441 session. Its owner serializes calls and drains
// events after each receive. The TLS layer supplies the authenticated identity.
class Http2Session {
public:
    using Bytes = std::vector<uint8_t>;
    using Headers = std::map<std::string, std::string>;
    struct Event {
        enum Kind { Settings, HeadersReceived, Data, End, GoAway } kind;
        int32_t stream;
        Headers headers{};
        Bytes data{};
    };

    explicit Http2Session(bool client, uint32_t max_concurrent_streams = 1);
    bool can_connect() const;
    int32_t connect(std::string authority, std::string path, bool secure, std::string node);
    void respond(int32_t stream, unsigned status, std::string node);
    void write(int32_t stream, Bytes bytes, bool end_stream = false);
    bool drained(int32_t stream) const;
    void reset(int32_t stream);
    void receive(std::span<const uint8_t> bytes);
    Bytes output();
    std::deque<Event> events();

private:
    struct Body { Bytes bytes; size_t offset{}; };
    std::map<int32_t, Body> bodies_;
    std::deque<Event> events_;
    Headers headers_;
    size_t header_bytes_{};
    std::unique_ptr<nghttp2_session, decltype(&nghttp2_session_del)> session_{nullptr, nghttp2_session_del};
};
}
