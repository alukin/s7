// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "http2_session.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace s7::transport::detail {
namespace {
void check(nghttp2_ssize rc)
{
    if (rc < 0) throw std::runtime_error(std::string("HTTP/2: ") + nghttp2_strerror(static_cast<int>(rc)));
}

auto fields(const Http2Session::Headers& headers)
{
    std::vector<nghttp2_nv> values;
    for (const auto& [name,value] : headers) {
        auto ptr = [](const std::string& s) { return reinterpret_cast<uint8_t*>(const_cast<char*>(s.data())); };
        values.push_back({ptr(name), ptr(value), name.size(), value.size(), NGHTTP2_NV_FLAG_NONE});
    }
    return values;
}
}

Http2Session::Http2Session(bool client, uint32_t max_concurrent_streams)
{
    nghttp2_session_callbacks* raw{};
    check(nghttp2_session_callbacks_new(&raw));
    std::unique_ptr<nghttp2_session_callbacks, decltype(&nghttp2_session_callbacks_del)> cb(raw, nghttp2_session_callbacks_del);
    nghttp2_session_callbacks_set_on_begin_headers_callback(raw, [](nghttp2_session*, const nghttp2_frame*, void* user) {
        auto& self = *static_cast<Http2Session*>(user);
        self.headers_.clear();
        self.header_bytes_ = 0;
        return 0;
    });
    nghttp2_session_callbacks_set_on_header_callback(raw, [](nghttp2_session*, const nghttp2_frame*, const uint8_t* name,
            size_t n, const uint8_t* value, size_t v, uint8_t, void* user) -> int {
        auto& self = *static_cast<Http2Session*>(user);
        self.header_bytes_ += n + v + 32;
        if (self.header_bytes_ > 16384) return NGHTTP2_ERR_TEMPORAL_CALLBACK_FAILURE;
        self.headers_.emplace(std::string(reinterpret_cast<const char*>(name), n),
                              std::string(reinterpret_cast<const char*>(value), v));
        return 0;
    });
    nghttp2_session_callbacks_set_on_frame_recv_callback(raw, [](nghttp2_session*, const nghttp2_frame* f, void* user) {
        auto& self = *static_cast<Http2Session*>(user);
        const auto id = f->hd.stream_id;
        if (f->hd.type == NGHTTP2_SETTINGS && !(f->hd.flags & NGHTTP2_FLAG_ACK))
            self.events_.push_back({Event::Settings, 0});
        if (f->hd.type == NGHTTP2_GOAWAY) self.events_.push_back({Event::GoAway, 0});
        if (f->hd.type == NGHTTP2_HEADERS)
            self.events_.push_back({Event::HeadersReceived, id, std::move(self.headers_)});
        if ((f->hd.type == NGHTTP2_DATA || f->hd.type == NGHTTP2_HEADERS) && (f->hd.flags & NGHTTP2_FLAG_END_STREAM))
            self.events_.push_back({Event::End, id});
        return 0;
    });
    nghttp2_session_callbacks_set_on_data_chunk_recv_callback(raw, [](nghttp2_session*, uint8_t, int32_t id,
            const uint8_t* data, size_t n, void* user) {
        static_cast<Http2Session*>(user)->events_.push_back({Event::Data, id, {}, {data,data+n}});
        return 0;
    });
    nghttp2_session_callbacks_set_on_stream_close_callback(raw, [](nghttp2_session*, int32_t id, uint32_t, void* user) {
        auto& self = *static_cast<Http2Session*>(user);
        self.bodies_.erase(id);
        self.events_.push_back({Event::End, id});
        return 0;
    });
    nghttp2_session* s{};
    check(client ? nghttp2_session_client_new(&s, raw, this) : nghttp2_session_server_new(&s, raw, this));
    session_.reset(s);
    const nghttp2_settings_entry settings[] = {{NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS, max_concurrent_streams},
        {NGHTTP2_SETTINGS_MAX_HEADER_LIST_SIZE, 16384}, {NGHTTP2_SETTINGS_ENABLE_CONNECT_PROTOCOL, 1}};
    check(nghttp2_submit_settings(s, 0, settings, client ? 2 : 3));
}

bool Http2Session::can_connect() const
{
    return nghttp2_session_get_remote_settings(session_.get(), NGHTTP2_SETTINGS_ENABLE_CONNECT_PROTOCOL) == 1;
}

int32_t Http2Session::connect(std::string authority, std::string path, bool secure, std::string node)
{
    if (!can_connect()) throw std::runtime_error("Peer did not enable HTTP/2 Extended CONNECT.");
    Headers headers{{":method","CONNECT"},{":protocol","websocket"},{":scheme",secure?"https":"http"},
                    {":authority",std::move(authority)},{":path",std::move(path)},{"sec-websocket-version","13"}};
    if (!node.empty()) headers.emplace("s7-node",std::move(node));
    const auto nv = fields(headers);
    auto id = nghttp2_submit_headers(session_.get(), 0, -1, nullptr, nv.data(), nv.size(), nullptr);
    check(id);
    return id;
}

void Http2Session::respond(int32_t stream, unsigned status, std::string node)
{
    Headers headers{{":status",std::to_string(status)}};
    if (!node.empty()) headers.emplace("s7-node", std::move(node));
    const auto nv = fields(headers);
    check(nghttp2_submit_headers(session_.get(), status == 200 ? 0 : NGHTTP2_FLAG_END_STREAM, stream, nullptr,
                                 nv.data(), nv.size(), nullptr));
}

void Http2Session::write(int32_t stream, Bytes bytes, bool end_stream)
{
    auto& body = bodies_[stream];
    if (!body.bytes.empty()) throw std::logic_error("HTTP/2 stream already has a pending write.");
    body = {std::move(bytes), 0};
    nghttp2_data_provider2 provider{};
    provider.source.ptr = &body;
    provider.read_callback = [](nghttp2_session*, int32_t, uint8_t* dst, size_t cap, uint32_t* flags,
                                nghttp2_data_source* source, void*) -> nghttp2_ssize {
        auto& pending = *static_cast<Body*>(source->ptr);
        const auto n = std::min(cap, pending.bytes.size() - pending.offset);
        std::memcpy(dst, pending.bytes.data() + pending.offset, n);
        pending.offset += n;
        if (pending.offset == pending.bytes.size()) {
            *flags = NGHTTP2_DATA_FLAG_EOF;
            pending = {};
        }
        return static_cast<nghttp2_ssize>(n);
    };
    check(nghttp2_submit_data2(session_.get(), end_stream ? NGHTTP2_FLAG_END_STREAM : 0, stream, &provider));
}

bool Http2Session::drained(int32_t stream) const
{
    auto it = bodies_.find(stream);
    return it == bodies_.end() || it->second.bytes.empty();
}

void Http2Session::reset(int32_t stream)
{
    check(nghttp2_submit_rst_stream(session_.get(), 0, stream, NGHTTP2_CANCEL));
}

void Http2Session::receive(std::span<const uint8_t> bytes)
{
    while (!bytes.empty()) {
        const auto n = nghttp2_session_mem_recv2(session_.get(), bytes.data(), bytes.size());
        check(n);
        if (!n) throw std::runtime_error("HTTP/2 decoder made no progress.");
        bytes = bytes.subspan(static_cast<size_t>(n));
    }
}

Http2Session::Bytes Http2Session::output()
{
    const uint8_t* data{};
    auto n = nghttp2_session_mem_send2(session_.get(), &data);
    check(n);
    return n ? Bytes(data, data+n) : Bytes{};
}

std::deque<Http2Session::Event> Http2Session::events() { return std::exchange(events_, {}); }
}
