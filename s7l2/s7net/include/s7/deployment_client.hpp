// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7NET_INCLUDE_S7_DEPLOYMENT_CLIENT_HPP
#define S7NET_INCLUDE_S7_DEPLOYMENT_CLIENT_HPP

// Deploying a diagram to the nodes its elements are placed on, as Studio
// does (S7_Control_Protocol_MVP.md, PREPARE / COMMIT / ABORT): assign the
// streams, check each node's identity and that its clock is synchronized
// (NODE_INFO lists the "utc" clock domain), that the producer and consumers of
// every stream share a data protocol version (and the TIMESTAMPS extension
// where the stream needs it), send the configuration to each node (by
// chunked transfer when it exceeds the node's max_configuration_bytes),
// prepare every node with the whole diagram, and commit only if every node is
// ready (otherwise abort the prepared ones).

#include <chrono>
#include <cstdint>
#include <optional>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <boost/json.hpp>

#include "s7/diagram_deployment.hpp"
#include "s7/element_registry.hpp"
#include "s7/transport.hpp"

namespace s7::deployment {

// Sends one control request to a node and returns its response; throws if
// the node cannot be reached.
using ControlRequester = std::function<boost::json::object(const RuntimeNode& node, const boost::json::object& request)>;

// One mTLS (or plain) control connection per node endpoint, opened on first
// use. Over TLS the server certificate's node identity must equal the node's
// node_uuid (when given).
class BeastControlRequester {
public:
    explicit BeastControlRequester(transport::TlsConfig tls) : tls_(std::move(tls)) {}

    auto operator()(const RuntimeNode& node, const boost::json::object& request) -> boost::json::object;

private:
    transport::TlsConfig tls_;
    std::map<std::string, std::shared_ptr<transport::BeastRuntimeNetEndpoint>> clients_;
};

struct DeployOptions {
    std::string deployment_id;    // empty: generated
    std::string project_revision; // empty: derived from the diagram's digest
    // Every node starts the new revision at the same UTC moment
    // (COMMIT_DEPLOYMENT activate_at_ns), this long after the commits begin.
    // Unset: 250 ms plus four times the nodes' summed request round trips
    // (at most 10 s). Zero: each node activates as its commit arrives.
    std::optional<std::chrono::milliseconds> activation_delay;
    // Studio's embedded node (ADR-030): it takes part in pairing and planning
    // but is not sent the deployment (Run runs its part); its NODE_INFO
    // (data_protocol) stands in for the reply it is not asked for.
    struct LocalNode {
        std::string node_uuid;
        boost::json::object node_info;
    };
    std::optional<LocalNode> local_node;
};

struct NodeOutcome {
    std::string node_uuid;
    std::string endpoint;
    // "committed", "ready" (prepared, then aborted), "not_ready", "error"
    std::string status;
    std::string message;
};

struct DeployResult {
    bool committed{false};
    std::string deployment_id;
    std::uint64_t revision{};
    std::string configuration_digest;
    std::optional<std::int64_t> activate_at_ns; // when every node starts the new revision (UTC)
    boost::json::object diagram; // with the streams as deployed
    std::vector<NodeOutcome> nodes;
    std::vector<std::string> errors;
};

// Build on the registry owner thread. Only self-contained values cross to
// the RPC worker, including validation diagnostics for an invalid plan.
class DeploymentPlan {
public:
    explicit DeploymentPlan(boost::json::object diagram,
                            const ElementRegistry& registry = ElementRegistry::instance());
    [[nodiscard]] DeployResult execute(const ControlRequester& request, const DeployOptions& options = {}) const;
private:
    boost::json::object diagram_;
    std::vector<std::string> errors_;
};

[[nodiscard]] auto deploy_diagram(boost::json::object diagram,
                                  const ControlRequester& request,
                                  const DeployOptions& options = {},
                                  const ElementRegistry& registry = ElementRegistry::instance()) -> DeployResult;

} // namespace s7::deployment

#endif // S7NET_INCLUDE_S7_DEPLOYMENT_CLIENT_HPP
