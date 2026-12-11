// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "quic_tls.hpp"

#include <openssl/err.h>
#include <stdexcept>

namespace s7::transport::detail {
namespace {

constexpr unsigned char protocols[]{2, 'h', '3'};

auto select_http3(SSL*, const unsigned char** out, unsigned char* size, const unsigned char* offered,
                  unsigned offered_size, void*) -> int
{
    unsigned char* negotiated{};
    if (SSL_select_next_proto(&negotiated, size, protocols, sizeof(protocols), offered, offered_size)
        != OPENSSL_NPN_NEGOTIATED) {
        return SSL_TLSEXT_ERR_ALERT_FATAL;
    }
    *out = negotiated;
    return SSL_TLSEXT_ERR_OK;
}

auto context(const SSL_METHOD* method, const TlsConfig& config, bool server) -> QuicTlsContext
{
    if (!config.enabled || config.ca_file.empty())
        throw std::invalid_argument("QUIC requires TLS and a trusted CA file.");
    QuicTlsContext ctx(SSL_CTX_new(method), SSL_CTX_free);
    if (!ctx || SSL_CTX_load_verify_locations(ctx.get(), config.ca_file.c_str(), nullptr) != 1)
        throw std::runtime_error("Could not initialize QUIC trust roots.");
    if (server || !config.cert_file.empty() || !config.key_file.empty()) {
        if (SSL_CTX_use_certificate_chain_file(ctx.get(), config.cert_file.c_str()) != 1
            || SSL_CTX_use_PrivateKey_file(ctx.get(), config.key_file.c_str(), SSL_FILETYPE_PEM) != 1
            || SSL_CTX_check_private_key(ctx.get()) != 1)
            throw std::runtime_error("Could not load matching QUIC certificate and key.");
    }
    return ctx;
}

} // namespace

auto quic_server_context(const TlsConfig& config, ListenerChannels channels) -> QuicTlsContext
{
    auto ctx = context(OSSL_QUIC_server_method(), config, true);
    const bool required = channels == ListenerChannels::Data || config.require_client_cert;
    SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER | (required ? SSL_VERIFY_FAIL_IF_NO_PEER_CERT : 0), nullptr);
    const std::string_view scope = channels == ListenerChannels::Data ? "s7/data" :
                                   channels == ListenerChannels::Control ? "s7/control" : "s7/shared";
    if (!SSL_CTX_set_session_id_context(ctx.get(), reinterpret_cast<const uint8_t*>(scope.data()),
                                        static_cast<unsigned>(scope.size())))
        throw std::runtime_error("Could not scope QUIC TLS tickets.");
    SSL_CTX_set_alpn_select_cb(ctx.get(), select_http3, nullptr);
    return ctx;
}

auto quic_client_context(const TlsConfig& config) -> QuicTlsContext
{
    auto ctx = context(OSSL_QUIC_client_method(), config, false);
    SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_PEER, nullptr);
    if (SSL_CTX_set_alpn_protos(ctx.get(), protocols, sizeof(protocols)) != 0)
        throw std::runtime_error("Could not configure HTTP/3 ALPN.");
    return ctx;
}

} // namespace s7::transport::detail
