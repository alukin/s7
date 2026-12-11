// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <nghttp3/nghttp3.h>
#include <openssl/ssl.h>
#include <s7/transport.hpp>
#include <deque>
#include <map>
#include <set>
#include <memory>
#include <span>

namespace s7::transport::detail {

// An established QUIC connection owned by its I/O thread. Each S7 link opens
// one bidirectional CONNECT stream; the other streams carry HTTP/3 state.
class Http3WebSocket {
public:
    Http3WebSocket(SSL* connection, bool client, ListenerChannels channels);
    Http3WebSocket(const Http3WebSocket&) = delete;
    auto operator=(const Http3WebSocket&) -> Http3WebSocket& = delete;

    // Call on socket readiness and QUIC timer expiry, after SSL_handle_events.
    void advance();
    // The peer must advertise extended CONNECT before opening a link.
    [[nodiscard]] auto can_connect() const -> bool { return extended_connect_; }
    void connect(std::string_view authority, std::string_view path);
    [[nodiscard]] auto drained() const -> bool { return outgoing_.empty(); }
    [[nodiscard]] auto open() const -> bool { return open_; }
    [[nodiscard]] bool refused() const { return refused_; }
    [[nodiscard]] auto ended() const -> bool { return ended_; }
    [[nodiscard]] auto path() const -> const std::string& { return path_; }
    void send(std::vector<std::uint8_t> frames);
    auto receive() -> std::vector<std::uint8_t>;

private:
    using Stream = std::unique_ptr<SSL, decltype(&SSL_free)>;
    auto new_stream(bool unidirectional) -> std::int64_t;
    void flush();
    void headers_complete(std::int64_t id);
    SSL* connection_;
    bool client_;
    ListenerChannels channels_;
    bool extended_connect_{};
    bool open_{};
    bool ended_{};
    bool refused_{};
    std::int64_t id_{-1};
    std::string path_;
    std::map<std::string, std::string, std::less<>> headers_;
    std::map<std::int64_t, Stream> streams_;
    std::set<std::int64_t> read_finished_;
    std::vector<std::uint8_t> incoming_;
    std::deque<std::vector<std::uint8_t>> outgoing_;
    bool submitted_{};
    std::size_t consumed_{};
    std::unique_ptr<nghttp3_conn, decltype(&nghttp3_conn_del)> h3_{nullptr, nghttp3_conn_del};
    nghttp3_data_reader reader_{};
};

} // namespace s7::transport::detail
