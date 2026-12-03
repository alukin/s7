// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <boost/asio/ip/address.hpp>
#include <openssl/ssl.h>
#include <string>

namespace s7::transport {

// Configure a fresh client connection from the parsed URL host (without port
// or IPv6 brackets). SNI selects a virtual server during the TLS handshake.
[[nodiscard]] inline bool set_tls_server_name(SSL* connection, std::string host)
{
    if (host.ends_with('.')) host.pop_back();
    if (host.empty() || host.find('\0') != std::string::npos) return false;
    boost::system::error_code error;
    boost::asio::ip::make_address(host, error);
    if (!error) return true;
    return SSL_set_tlsext_host_name(connection, host.c_str()) == 1;
}

} // namespace s7::transport
