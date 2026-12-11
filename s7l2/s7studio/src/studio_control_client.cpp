// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#include "studio_control_client.hpp"

#include <stdexcept>

namespace s7studio::ui {

auto requestStudioControl(const std::string& endpoint, const std::string& requestJson,
                          const s7::transport::TlsConfig& tls, const std::atomic_bool& cancelled,
                          const std::chrono::milliseconds timeout, std::string expectedNodeUuid) -> StudioControlReply
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + timeout;
    auto interrupted = [&] { return cancelled.load() || Clock::now() >= deadline; };
    s7::transport::TransportLimits limits;
    limits.handshake_timeout = timeout;
    try {
        if (interrupted()) throw std::runtime_error("Control request interrupted");
        s7::transport::BeastRuntimeNetEndpoint client(limits);
        const auto security = s7::transport::parse_ws_url(endpoint).secure ? tls : s7::transport::TlsConfig{};
        client.configure_client(endpoint, security, false, std::move(expectedNodeUuid), interrupted);
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        return {client.request_control_json(requestJson, remaining, interrupted), client.server_certificate()};
    } catch (...) {
        if (cancelled.load()) throw std::runtime_error("Control request cancelled");
        if (Clock::now() >= deadline) throw std::runtime_error("Control request timed out");
        throw;
    }
}

} // namespace s7studio::ui
