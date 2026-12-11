// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "../src/quic_tls.hpp"
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>
#include <openssl/err.h>
#include <algorithm>
#include <chrono>
#include <iostream>
#include <thread>

using namespace s7::transport;
using namespace std::chrono_literals;

namespace {

using Socket = boost::asio::ip::udp::socket;
using Session = std::unique_ptr<SSL, decltype(&SSL_free)>;

void check(bool ok, const char* operation)
{
    if (!ok) {
        ERR_print_errors_fp(stderr);
        throw std::runtime_error(operation);
    }
}

auto config(std::string name) -> TlsConfig
{
    const std::string dir = S7_TEST_CERT_DIR "/";
    return {.enabled = true,
            .cert_file = name.empty() ? "" : dir + name + ".cert.pem",
            .key_file = name.empty() ? "" : dir + name + ".key.pem",
            .ca_file = dir + "s7_root_ca.cert.pem",
            .require_client_cert = false};
}

void handshake(std::string client_name, bool allowed)
{
    boost::asio::io_context io;
    const auto loopback = boost::asio::ip::address_v4::loopback();
    Socket server_socket(io, {loopback, 0}), client_socket(io, {loopback, 0});
    auto server_ctx = detail::quic_server_context(config("s7_runtime_node"), ListenerChannels::Data);
    auto client_ctx = detail::quic_client_context(config(client_name));
    Session listener(SSL_new_listener(server_ctx.get(), 0), SSL_free), client(SSL_new(client_ctx.get()), SSL_free);
    check(listener && client, "create QUIC sessions");
    check(SSL_set_fd(listener.get(), static_cast<int>(server_socket.native_handle())) == 1, "server fd");
    check(SSL_set_blocking_mode(listener.get(), 0) == 1 && SSL_listen(listener.get()) == 1, "listen");
    check(SSL_set_fd(client.get(), static_cast<int>(client_socket.native_handle())) == 1, "client fd");
    const auto endpoint = server_socket.local_endpoint();
    const auto bytes = loopback.to_bytes();
    std::unique_ptr<BIO_ADDR, decltype(&BIO_ADDR_free)> addr(BIO_ADDR_new(), BIO_ADDR_free);
    check(addr && BIO_ADDR_rawmake(addr.get(), AF_INET, bytes.data(), bytes.size(), htons(endpoint.port())) == 1,
          "peer address");
    check(SSL_set1_initial_peer_addr(client.get(), addr.get()) == 1 && SSL_set_blocking_mode(client.get(), 0) == 1,
          "configure QUIC client");
    Session accepted(nullptr, SSL_free);
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    bool verified = false;
    while (std::chrono::steady_clock::now() < deadline && !verified) {
        ERR_clear_error();
        if (!SSL_is_init_finished(client.get())) SSL_connect(client.get());
        SSL_handle_events(client.get());
        if (!accepted)
            accepted.reset(SSL_accept_connection(listener.get(), SSL_ACCEPT_CONNECTION_NO_BLOCK));
        if (accepted) {
            const int result = SSL_accept(accepted.get());
            if (result == 1) verified = true;
            else {
                const auto error = SSL_get_error(accepted.get(), result);
                if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) break;
            }
        }
        std::this_thread::sleep_for(1ms);
    }
    check(verified == allowed, "unexpected mTLS admission");
    if (allowed) {
        const auto cert = verified_peer_certificate_of(accepted.get());
        check(cert.has_value(), "missing verified Studio certificate");
        check(std::ranges::find(cert->key_purpose_oids, std::string("2.25.4266950079767543379770189370854073200"))
              != cert->key_purpose_oids.end(), "missing Studio key purpose");
        const unsigned char* protocol{};
        unsigned size{};
        SSL_get0_alpn_selected(accepted.get(), &protocol, &size);
        check(std::string_view(reinterpret_cast<const char*>(protocol), size) == "h3", "wrong ALPN");
    }
}
}

int main()
{
    try {
        handshake("s7_studio", true);
        handshake("", false);
        handshake("s7_untrusted_studio", false);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
