// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once
#include "../src/http2_tunnel.hpp"
#include "../src/websocket_frames.hpp"
#include <boost/asio/write.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <array>

namespace s7::transport::test {
// Blocking test peer. The caller owns the underlying TCP/TLS handshake.
template<class Stream> class Http2Socket {
public:
    template<class... Args> explicit Http2Socket(Args&&... args) : socket_(std::forward<Args>(args)...) {}
    using next_layer_type = Stream;
    Stream& next_layer() { return socket_; }
    void handshake(std::string authority, std::string path) { start(true, std::move(authority), std::move(path)); }
    void accept() { start(false, {}, {}); }
    void binary(bool value) { binary_ = value; }
    void write(boost::asio::const_buffer bytes) {
        tunnel_->write(detail::ws_frame(client_, binary_ ? 2 : 1,
                      {static_cast<const uint8_t*>(bytes.data()), bytes.size()}));
        flush();
        while (!tunnel_->drained()) pump();
    }
    void read(boost::beast::flat_buffer& buffer) {
        for (;;) {
            if (auto message = decoder_->next()) {
                if (message->opcode == 8) throw boost::system::system_error(boost::asio::error::eof);
                auto out = buffer.prepare(message->payload.size());
                buffer.commit(boost::asio::buffer_copy(out, boost::asio::buffer(message->payload)));
                return;
            }
            pump();
        }
    }
    void read(boost::beast::flat_buffer& buffer, boost::system::error_code& ec) {
        try { read(buffer); ec.clear(); }
        catch (const boost::system::system_error& error) { ec = error.code(); }
    }
private:
    Stream socket_;
    bool client_{}, binary_{true};
    std::optional<detail::FrameDecoder> decoder_;
    std::optional<detail::Http2Tunnel> tunnel_;
    void start(bool client, std::string authority, std::string path) {
        client_ = client;
        constexpr bool tls = requires(Stream& s) { s.next_layer(); };
        tunnel_.emplace(client, tls, true, true, "", std::move(authority), std::move(path));
        decoder_.emplace(client, 4*1024*1024);
        flush();
        while (!tunnel_->open()) pump();
    }
    void flush() {
        for (;;) {
            auto wire = tunnel_->output();
            if (wire.empty()) return;
            boost::asio::write(socket_, boost::asio::buffer(wire));
        }
    }
    void pump() {
        std::array<uint8_t,16384> bytes;
        auto n = socket_.read_some(boost::asio::buffer(bytes));
        tunnel_->receive(std::span(bytes).first(n));
        flush();
        decoder_->append(tunnel_->read());
        if (tunnel_->ended()) throw boost::system::system_error(boost::asio::error::eof);
    }
};
}
