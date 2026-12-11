// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "http3_websocket.hpp"

#include <array>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace s7::transport::detail {
namespace {
void check(nghttp3_ssize result)
{
    if (result < 0) throw std::runtime_error(nghttp3_strerror(static_cast<int>(result)));
}
auto field(std::string_view name, std::string_view value) -> nghttp3_nv
{
    return {reinterpret_cast<const uint8_t*>(name.data()), reinterpret_cast<const uint8_t*>(value.data()),
            name.size(), value.size(), NGHTTP3_NV_FLAG_NONE};
}
auto text(nghttp3_rcbuf* buffer) -> std::string
{
    const auto vec = nghttp3_rcbuf_get_buf(buffer);
    return {reinterpret_cast<const char*>(vec.base), vec.len};
}
auto pending(SSL* stream, int result) -> bool
{
    const auto error = SSL_get_error(stream, result);
    return error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE;
}
}

Http3WebSocket::Http3WebSocket(SSL* connection, bool client, ListenerChannels channels)
    : connection_(connection), client_(client), channels_(channels)
{
    if (!SSL_is_init_finished(connection) || SSL_get_verify_result(connection) != X509_V_OK)
        throw std::runtime_error("QUIC handshake incomplete or certificate verification failed.");
    if (SSL_set_default_stream_mode(connection, SSL_DEFAULT_STREAM_MODE_NONE) != 1 ||
        SSL_set_incoming_stream_policy(connection, SSL_INCOMING_STREAM_POLICY_ACCEPT, 0) != 1)
        throw std::runtime_error("Could not enable explicit QUIC streams.");

    nghttp3_callbacks cb{};
    cb.recv_settings2 = [](nghttp3_conn*, const nghttp3_proto_settings* settings, void* self) {
        static_cast<Http3WebSocket*>(self)->extended_connect_ = settings->enable_connect_protocol;
        return 0;
    };
    cb.begin_headers = [](nghttp3_conn*, int64_t id, void* self, void*) {
        auto& ws = *static_cast<Http3WebSocket*>(self);
        if (ws.id_ >= 0 && ws.id_ != id) return NGHTTP3_ERR_CALLBACK_FAILURE;
        ws.id_ = id;
        ws.headers_.clear();
        return 0;
    };
    cb.recv_header = [](nghttp3_conn*, int64_t, int32_t, nghttp3_rcbuf* name, nghttp3_rcbuf* value, uint8_t, void* self, void*) {
        auto& headers = static_cast<Http3WebSocket*>(self)->headers_;
        if (!headers.emplace(text(name), text(value)).second) return NGHTTP3_ERR_CALLBACK_FAILURE;
        return 0;
    };
    cb.end_headers = [](nghttp3_conn*, int64_t id, int, void* self, void*) {
        try {
            static_cast<Http3WebSocket*>(self)->headers_complete(id);
            return 0;
        } catch (const std::exception&) {
            return NGHTTP3_ERR_CALLBACK_FAILURE;
        }
    };
    cb.recv_data = [](nghttp3_conn*, int64_t id, const uint8_t* data, size_t len, void* self, void*) {
        auto& ws = *static_cast<Http3WebSocket*>(self);
        if (ws.id_ != id || !ws.open_) return NGHTTP3_ERR_CALLBACK_FAILURE;
        ws.incoming_.insert(ws.incoming_.end(), data, data + len);
        return 0;
    };
    cb.end_stream = [](nghttp3_conn*, int64_t id, void* self, void*) {
        auto& ws = *static_cast<Http3WebSocket*>(self);
        if (ws.id_ == id) ws.ended_ = true;
        return 0;
    };
    reader_.read_data = [](nghttp3_conn*, int64_t, nghttp3_vec* vec, size_t, uint32_t*, void* self, void*) -> nghttp3_ssize {
        auto& ws = *static_cast<Http3WebSocket*>(self);
        if (ws.submitted_ || ws.outgoing_.empty()) return NGHTTP3_ERR_WOULDBLOCK;
        auto& next = ws.outgoing_.front();
        vec[0] = {next.data(), next.size()};
        ws.submitted_ = true;
        return 1;
    };
    cb.acked_stream_data = [](nghttp3_conn*, int64_t, uint64_t count, void* self, void*) {
        auto& ws = *static_cast<Http3WebSocket*>(self);
        if (!ws.submitted_ || ws.outgoing_.empty()) return NGHTTP3_ERR_CALLBACK_FAILURE;
        ws.consumed_ += count;
        if (ws.consumed_ == ws.outgoing_.front().size()) {
            ws.outgoing_.pop_front();
            ws.submitted_ = false;
            ws.consumed_ = 0;
        }
        return 0;
    };
    nghttp3_settings settings;
    nghttp3_settings_default(&settings);
    settings.enable_connect_protocol = !client;
    settings.max_field_section_size = 16384;
    nghttp3_conn* h3{};
    check(client ? nghttp3_conn_client_new(&h3, &cb, &settings, nullptr, this)
                 : nghttp3_conn_server_new(&h3, &cb, &settings, nullptr, this));
    h3_.reset(h3);
    const auto control = new_stream(true);
    const auto encoder = new_stream(true);
    const auto decoder = new_stream(true);
    check(nghttp3_conn_bind_control_stream(h3, control));
    check(nghttp3_conn_bind_qpack_streams(h3, encoder, decoder));
}

auto Http3WebSocket::new_stream(bool uni) -> std::int64_t
{
    Stream stream(SSL_new_stream(connection_, uni ? SSL_STREAM_FLAG_UNI : 0), SSL_free);
    if (!stream) throw std::runtime_error("Could not open QUIC stream.");
    const auto id = static_cast<std::int64_t>(SSL_get_stream_id(stream.get()));
    streams_.emplace(id, std::move(stream));
    return id;
}

void Http3WebSocket::connect(std::string_view authority, std::string_view path)
{
    if (!client_ || !extended_connect_ || id_ >= 0) throw std::logic_error("HTTP/3 CONNECT unavailable.");
    id_ = new_stream(false);
    path_ = path;
    const std::array fields{field(":method", "CONNECT"), field(":scheme", "https"), field(":authority", authority),
                            field(":path", path), field(":protocol", "websocket"), field("sec-websocket-version", "13")};
    check(nghttp3_conn_submit_request(h3_.get(), id_, fields.data(), fields.size(), &reader_, nullptr));
}

void Http3WebSocket::headers_complete(int64_t id)
{
    if (client_) {
        const auto& status = headers_[":status"];
        if (status.size() != 3 || status.front() != '2') throw std::runtime_error("CONNECT refused.");
        open_ = true;
        return;
    }
    path_ = headers_[":path"];
    std::string_view status = "200";
    if (headers_[":method"] != "CONNECT" || headers_[":protocol"] != "websocket" || headers_[":scheme"] != "https" ||
        headers_[":authority"].empty() || headers_["sec-websocket-version"] != "13" || headers_.contains("sec-websocket-key"))
        status = "400";
    else if (path_.ends_with("/data") && channels_ != ListenerChannels::Control) {
        if (!SSL_get0_peer_certificate(connection_)) status = "403";
    } else if (!path_.ends_with("/control") || channels_ == ListenerChannels::Data) status = "404";
    open_ = status == "200";
    refused_ = !open_;
    const auto response = field(":status", status);
    check(nghttp3_conn_submit_response(h3_.get(), id, &response, 1, open_ ? &reader_ : nullptr));
}

void Http3WebSocket::send(std::vector<uint8_t> frames)
{
    if (!open_ || ended_) throw std::logic_error("HTTP/3 WebSocket closed.");
    if (frames.empty()) return;
    outgoing_.push_back(std::move(frames));
    check(nghttp3_conn_resume_stream(h3_.get(), id_));
    flush();
}

auto Http3WebSocket::receive() -> std::vector<uint8_t> { return std::exchange(incoming_, {}); }

void Http3WebSocket::flush()
{
    for (;;) {
        std::array<nghttp3_vec, 8> vec{};
        int64_t id;
        int fin;
        const auto count = nghttp3_conn_writev_stream(h3_.get(), &id, &fin, vec.data(), vec.size());
        check(count);
        if (id < 0) return;
        auto* stream = streams_.at(id).get();
        size_t written{};
        if (count > 0) {
            const auto result = SSL_write_ex(stream, vec[0].base, vec[0].len, &written);
            if (result != 1) {
                if (!pending(stream, result)) throw std::runtime_error("QUIC stream write failed.");
                nghttp3_conn_block_stream(h3_.get(), id);
                continue;
            }
        } else if (fin && !SSL_stream_conclude(stream, 0)) throw std::runtime_error("QUIC stream FIN failed.");
        check(nghttp3_conn_add_write_offset(h3_.get(), id, written));
        // OpenSSL copies accepted bytes and owns retransmission. Release the corresponding
        // nghttp3 storage now. This is independent of S7 stream acknowledgements.
        check(nghttp3_conn_add_ack_offset(h3_.get(), id, written));
        if (id == id_ && !outgoing_.empty() && !submitted_)
            check(nghttp3_conn_resume_stream(h3_.get(), id));
    }
}

void Http3WebSocket::advance()
{
    SSL_CONN_CLOSE_INFO info{};
    if (SSL_get_conn_close_info(connection_, &info, sizeof(info)) == 1) {
        ended_ = true;
        return;
    }
    while (SSL* next = SSL_accept_stream(connection_, SSL_ACCEPT_STREAM_NO_BLOCK)) {
        const auto id = static_cast<int64_t>(SSL_get_stream_id(next));
        streams_.emplace(id, Stream(next, SSL_free));
    }
    std::array<uint8_t, 16384> buf;
    for (const auto& [id, stream] : streams_) {
        if (SSL_get_stream_type(stream.get()) & SSL_STREAM_TYPE_WRITE)
            check(nghttp3_conn_unblock_stream(h3_.get(), id));
        if (!(SSL_get_stream_type(stream.get()) & SSL_STREAM_TYPE_READ) || read_finished_.contains(id)) continue;
        size_t n{};
        const auto result = SSL_read_ex(stream.get(), buf.data(), buf.size(), &n);
        if (result != 1 && pending(stream.get(), result)) continue;
        const auto fin = result != 1 && SSL_get_error(stream.get(), result) == SSL_ERROR_ZERO_RETURN;
        if (result != 1 && !fin) throw std::runtime_error("QUIC stream read failed.");
        const auto ts = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        check(nghttp3_conn_read_stream2(h3_.get(), id, buf.data(), n, fin, static_cast<nghttp3_tstamp>(ts)));
        if (fin) read_finished_.insert(id);
    }
    flush();
}

} // namespace s7::transport::detail
