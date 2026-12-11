// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <s7/transport.hpp>
#include <openssl/ssl.h>
#include <memory>

namespace s7::transport::detail {

using QuicTlsContext = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;

[[nodiscard]] auto quic_server_context(const TlsConfig& config, ListenerChannels channels) -> QuicTlsContext;
[[nodiscard]] auto quic_client_context(const TlsConfig& config) -> QuicTlsContext;

} // namespace s7::transport::detail
