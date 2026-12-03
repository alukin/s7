// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/deployment_client.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <unordered_map>

#include "s7/base64url.hpp"
#include "s7/clock_sync.hpp"
#include "s7/canonical_json.hpp"
#include "s7/schema_library.hpp"
#include "s7/type_inference.hpp"

namespace s7::deployment {

namespace json = boost::json;

namespace {

auto string_of(const json::object& object, const char* key) -> std::string
{
    const auto* value = object.if_contains(key);
    return value && value->is_string() ? std::string(value->as_string()) : std::string{};
}

auto describe(const json::object& response) -> std::string
{
    if (string_of(response, "type") == "ERROR") {
        return string_of(response, "code") + ": " + string_of(response, "message");
    }
    if (const auto* issues = response.if_contains("incompatibilities"); issues && issues->is_array()) {
        std::string text;
        for (const auto& issue : issues->as_array()) {
            if (issue.is_object()) {
                text += (text.empty() ? "" : "; ") + string_of(issue.as_object(), "code") + ": " + string_of(issue.as_object(), "message");
            }
        }
        if (!text.empty()) {
            return text;
        }
    }
    return json::serialize(response);
}

auto request_object(const std::string& type, const std::string& request_id) -> json::object
{
    return json::object{{"type", type}, {"request_id", request_id}, {"protocol_version", 1}};
}

// NODE_INFO.control_limits of a node; nodes that advertise none take
// configurations of up to 1 MiB directly (the MVP chunk size).
struct ControlLimits {
    std::uint64_t max_configuration_bytes{1024 * 1024};
    std::uint64_t max_chunk_bytes{1024 * 1024};
};

auto control_limits_of(const json::object& node_info) -> ControlLimits
{
    ControlLimits limits;
    if (const auto* advertised = node_info.if_contains("control_limits"); advertised && advertised->is_object()) {
        const auto& fields = advertised->as_object();
        auto read = [&](const char* key, std::uint64_t& into) {
            if (const auto* value = fields.if_contains(key); value && (value->is_uint64() || (value->is_int64() && value->as_int64() > 0))) {
                into = value->to_number<std::uint64_t>();
            }
        };
        read("max_configuration_bytes", limits.max_configuration_bytes);
        read("max_chunk_bytes", limits.max_chunk_bytes);
    }
    limits.max_chunk_bytes = std::clamp<std::uint64_t>(limits.max_chunk_bytes, 1, 1024 * 1024);
    return limits;
}

// Whether NODE_INFO lists the shared "utc" clock domain (its clock is
// synchronized within its bound).
auto has_utc_domain(const json::object& node_info) -> bool
{
    const auto* domains = node_info.if_contains("clock_domains");
    if (!domains || !domains->is_array()) {
        return false;
    }
    return std::ranges::any_of(domains->as_array(), [](const json::value& domain) {
        return domain.is_object() && string_of(domain.as_object(), "id") == "utc";
    });
}

// NODE_INFO.data_protocol of a node: packet versions, extensions ("0x8001")
// and the signal types it transports (none listed: the original v1 catalog).
struct DataProtocol {
    std::vector<std::uint64_t> packet_versions;
    std::vector<std::string> extensions;
    std::optional<std::vector<std::string>> signal_types;
    std::vector<std::uint64_t> array_streams; // array stream profile versions (NetArraySink / NetArraySource)

    [[nodiscard]] bool transports(const SignalType type) const
    {
        if (!signal_types) {
            return wire::in_original_type_catalog(type);
        }
        return std::ranges::find(*signal_types, signal_type_name(type)) != signal_types->end();
    }
};

auto data_protocol_of(const json::object& node_info) -> std::optional<DataProtocol>
{
    const auto* protocol = node_info.if_contains("data_protocol");
    if (!protocol || !protocol->is_object()) {
        return std::nullopt;
    }
    DataProtocol result;
    if (const auto* versions = protocol->as_object().if_contains("packet_versions"); versions && versions->is_array()) {
        for (const auto& version : versions->as_array()) {
            if (version.is_int64() || version.is_uint64()) {
                result.packet_versions.push_back(version.to_number<std::uint64_t>());
            }
        }
    }
    if (const auto* extensions = protocol->as_object().if_contains("extensions"); extensions && extensions->is_array()) {
        for (const auto& extension : extensions->as_array()) {
            if (extension.is_string()) {
                result.extensions.emplace_back(extension.as_string());
            }
        }
    }
    if (const auto* versions = protocol->as_object().if_contains("array_streams"); versions && versions->is_array()) {
        for (const auto& version : versions->as_array()) {
            if (version.is_int64() || version.is_uint64()) result.array_streams.push_back(version.to_number<std::uint64_t>());
        }
    }
    if (const auto* types = protocol->as_object().if_contains("signal_types"); types && types->is_array()) {
        auto& names = result.signal_types.emplace();
        for (const auto& type : types->as_array()) {
            if (type.is_string()) {
                names.emplace_back(type.as_string());
            }
        }
    }
    return result;
}

// Wire draft section 12.1 item 4: no in-band negotiation, so every stream's
// producer and consumers must share a packet version, every end must transport
// the stream's type (ADR-023), and a stream with per-packet timestamps needs
// the TIMESTAMPS extension at both ends.
auto check_data_protocols(const json::object& diagram, const std::unordered_map<std::string, DataProtocol>& protocols)
    -> std::vector<std::string>
{
    std::vector<std::string> errors;
    const auto timestamps_extension = std::format("0x{:04X}", wire::kTimestampsExtension);
    // Every explicit boundary pair: a common packet version, the pinned type at
    // every end, and the array profile for array streams.
    for (const auto& pair : explicit_boundaries(diagram)) {
        const auto name = "Stream " + wire::to_string(pair.stream_id);
        std::vector<std::string> ends{pair.producer.node_uuid};
        for (const auto& consumer : pair.consumers) ends.push_back(consumer.node_uuid);
        const auto& producer = protocols.at(pair.producer.node_uuid);
        for (const auto& consumer : pair.consumers) {
            const auto& other = protocols.at(consumer.node_uuid);
            if (!std::ranges::any_of(producer.packet_versions, [&](const auto v) { return std::ranges::find(other.packet_versions, v) != other.packet_versions.end(); })) {
                errors.push_back(name + ": nodes " + pair.producer.node_uuid + " and " + consumer.node_uuid + " share no data packet version.");
            }
        }
        for (const auto& node : ends) {
            if (pair.type && !protocols.at(node).transports(*pair.type)) {
                errors.push_back(name + " carries " + std::string(signal_type_name(*pair.type)) + ", which node " + node +
                                 " does not transport (NODE_INFO.data_protocol.signal_types).");
            }
            if (pair.per_packet_timestamps &&
                std::ranges::find(protocols.at(node).extensions, timestamps_extension) == protocols.at(node).extensions.end()) {
                errors.push_back(name + " carries per-packet timestamps, which node " + node + " does not support (extension " +
                                 timestamps_extension + ").");
            }
            if (pair.kind == BoundaryKind::Array && std::ranges::find(protocols.at(node).array_streams, 1u) == protocols.at(node).array_streams.end()) {
                errors.push_back(name + " carries arrays, which node " + node + " does not support (NODE_INFO.data_protocol.array_streams).");
            }
        }
    }
    std::ranges::sort(errors);
    errors.erase(std::ranges::unique(errors).begin(), errors.end());
    return errors;
}

} // namespace

auto infer_output_types(const json::object& diagram, const ElementRegistry& registry) -> OutputTypeLookup
{
    auto schema_json = diagram_schema(diagram);
    if (!schema_json.contains("connections")) {
        schema_json["connections"] = json::array{};
    }
    const auto schema = SchemaLibraryLoader::build_schema(schema_json, registry);
    auto resolved = TypeResolver::resolve(schema);
    if (!resolved.ok()) {
        throw std::invalid_argument("Diagram types do not resolve: " + resolved.errors.front());
    }
    auto types = std::make_shared<std::unordered_map<std::string, std::vector<SignalType>>>();
    for (std::size_t index = 0; index < schema.elements().size(); ++index) {
        auto& ports = (*types)[schema.elements()[index].id];
        for (const auto& port : resolved.factories[index]()->output_ports()) {
            ports.push_back(port.type);
        }
    }
    return [types](const std::string& element, const std::size_t port) -> std::optional<SignalType> {
        const auto it = types->find(element);
        if (it == types->end() || port >= it->second.size()) {
            return std::nullopt;
        }
        return it->second[port];
    };
}

auto BeastControlRequester::operator()(const RuntimeNode& node, const json::object& request) -> json::object
{
    auto& client = clients_[node.endpoint + "#" + node.node_uuid];
    if (!client) {
        auto endpoint = std::make_shared<transport::BeastRuntimeNetEndpoint>();
        endpoint->configure_client(node.endpoint, tls_, false, node.node_uuid);
        client = std::move(endpoint);
    }
    return parse_json_precise(client->request_control_json(json::serialize(request))).as_object();
}

auto deploy_diagram(json::object diagram, const OutputTypeLookup& output_types, const ControlRequester& request,
                    const DeployOptions& options, const ElementRegistry& registry) -> DeployResult
{
    DeployResult result;
    static_cast<void>(output_types); // types come from the explicit boundary elements; kept for API compatibility
    result.errors = check_network_boundaries(diagram);
    if (!result.errors.empty()) {
        return result;
    }
    result.errors = plan_causal_schedule(diagram, registry);
    if (!result.errors.empty()) return result;
    result.diagram = diagram;

    std::unordered_map<std::string, RuntimeNode> known;
    for (auto& node : parse_runtime_nodes(diagram)) {
        known.emplace(node.node_uuid, std::move(node));
    }
    std::vector<RuntimeNode> targets;
    std::unordered_map<std::string, DataProtocol> protocols;
    for (const auto& uuid : placed_nodes(diagram)) {
        if (options.local_node && uuid == options.local_node->node_uuid) {
            if (const auto protocol = data_protocol_of(options.local_node->node_info)) protocols[uuid] = *protocol;
            continue; // Studio's embedded node runs its part with Run
        }
        const auto& node = known.at(uuid); // check_network_boundaries checked placement
        if (node.endpoint.empty()) {
            result.errors.push_back("Node " + uuid + " has no endpoint in 'runtime_nodes'.");
        }
        targets.push_back(node);
        result.nodes.push_back(NodeOutcome{node.node_uuid, node.endpoint, "error", {}});
    }
    if (targets.empty()) {
        result.errors.push_back("No element is placed on a remote node: nothing to deploy (Run runs the parts placed on this Studio).");
    }
    if (!result.errors.empty()) {
        return result;
    }

    // Each node must be the one the diagram names, and report its active
    // revision and the data protocol it speaks.
    std::vector<std::uint64_t> active(targets.size());
    std::vector<ControlLimits> limits(targets.size());
    std::chrono::nanoseconds round_trips{}; // summed over the nodes
    for (std::size_t i = 0; i < targets.size(); ++i) {
        try {
            const auto hello = request(targets[i], request_object("HELLO", "hello-" + std::to_string(i)));
            if (string_of(hello, "type") != "HELLO_OK" || string_of(hello, "node_uuid") != targets[i].node_uuid) {
                result.nodes[i].message = "The node at " + targets[i].endpoint + " is " + string_of(hello, "node_uuid") + ", not " +
                                          targets[i].node_uuid + ".";
                result.errors.push_back(result.nodes[i].message);
                continue;
            }
            const auto list = request(targets[i], request_object("LIST_DEPLOYMENTS", "list-" + std::to_string(i)));
            const auto* revision = list.if_contains("active_revision");
            active[i] = revision && (revision->is_int64() || revision->is_uint64()) ? revision->to_number<std::uint64_t>() : 0;
            const auto asked = std::chrono::steady_clock::now();
            const auto info = request(targets[i], request_object("GET_NODE_INFO", "info-" + std::to_string(i)));
            round_trips += std::chrono::steady_clock::now() - asked;
            limits[i] = control_limits_of(info);
            if (!targets[i].receive_from.empty()) {
                const auto* supported = info.if_contains("frame_receive_pacing");
                if (!supported || !supported->is_bool() || !supported->as_bool())
                    result.errors.push_back("Node " + targets[i].node_uuid + " does not support frame receive pacing.");
            }
            if (diagram.contains("causal_schedule")) {
                const auto* versions = info.if_contains("causal_schedule_versions");
                const bool supported = versions && versions->is_array() && std::ranges::any_of(versions->as_array(), [](const auto& v) {
                    return (v.is_int64() || v.is_uint64()) && v.template to_number<std::int64_t>() == 1;
                });
                if (!supported) result.errors.push_back("Node " + targets[i].node_uuid +
                    " does not support causal schedule v1; update its runtime before deploying this network graph.");
            }
            // Deployed nodes compare times in the shared "utc" domain: each must
            // report its clock synchronized within its bound.
            if (!has_utc_domain(info)) {
                const auto* sync = info.if_contains("clock_sync");
                result.nodes[i].message = "The clock of the node at " + targets[i].endpoint + " is not synchronized (" +
                                          (sync ? json::serialize(*sync) : std::string("no clock_sync reported")) + ").";
                result.errors.push_back(result.nodes[i].message);
            }
            if (const auto protocol = data_protocol_of(info)) {
                protocols[targets[i].node_uuid] = *protocol;
            } else {
                result.nodes[i].message = "The node at " + targets[i].endpoint + " does not advertise its data protocol (NODE_INFO.data_protocol).";
                result.errors.push_back(result.nodes[i].message);
            }
        } catch (const std::exception& ex) {
            result.nodes[i].message = ex.what();
            result.errors.push_back(targets[i].endpoint + ": " + ex.what());
        }
    }
    if (!result.errors.empty()) {
        return result;
    }
    result.errors = check_data_protocols(diagram, protocols);
    if (!result.errors.empty()) {
        return result;
    }

    // The configuration every node receives, digested as the nodes will parse it.
    json::object configuration{{"diagram", diagram}};
    const auto content_digest = configuration_digest(parse_json_precise(json::serialize(configuration)));
    configuration["project_revision"] = options.project_revision.empty() ? "diagram:" + content_digest.substr(7, 16) : options.project_revision;
    configuration = parse_json_precise(json::serialize(configuration)).as_object();
    result.configuration_digest = configuration_digest(configuration);
    configuration["configuration_digest"] = result.configuration_digest;
    result.revision = *std::ranges::max_element(active) + 1;
    result.deployment_id = options.deployment_id.empty() ? "dep-" + result.configuration_digest.substr(7, 12) + "-r" +
                                                               std::to_string(result.revision)
                                                         : options.deployment_id;

    // Prepare everywhere; commit only if every node is ready. A configuration
    // larger than a node takes directly goes by chunked transfer first.
    const auto configuration_text = json::serialize(configuration);
    const auto transfer_id = "transfer-" + result.configuration_digest.substr(7, 16) + "-r" + std::to_string(result.revision);
    auto transfer = [&](const std::size_t i) {
        auto expect_type = [&](const json::object& response, const char* type) {
            if (string_of(response, "type") != type) {
                throw std::runtime_error("configuration transfer: " + describe(response));
            }
        };
        auto begin = request_object("BEGIN_CONFIGURATION_TRANSFER", "begin-" + std::to_string(i));
        begin["transfer_id"] = transfer_id;
        begin["total_bytes"] = configuration_text.size();
        begin["configuration_digest"] = result.configuration_digest;
        expect_type(request(targets[i], begin), "CONFIGURATION_TRANSFER_STARTED");
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(configuration_text.data());
        std::uint64_t index = 0;
        for (std::size_t offset = 0; offset < configuration_text.size(); offset += limits[i].max_chunk_bytes, ++index) {
            const auto length = std::min<std::size_t>(limits[i].max_chunk_bytes, configuration_text.size() - offset);
            auto chunk = request_object("CONFIGURATION_CHUNK", "chunk-" + std::to_string(i) + "-" + std::to_string(index));
            chunk["transfer_id"] = transfer_id;
            chunk["index"] = index;
            chunk["offset"] = offset;
            chunk["data"] = encode_base64url({bytes + offset, length});
            expect_type(request(targets[i], chunk), "CONFIGURATION_CHUNK_ACCEPTED");
        }
        auto end = request_object("END_CONFIGURATION_TRANSFER", "end-" + std::to_string(i));
        end["transfer_id"] = transfer_id;
        expect_type(request(targets[i], end), "CONFIGURATION_TRANSFER_COMPLETE");
    };
    std::vector<std::string> tokens(targets.size());
    for (std::size_t i = 0; i < targets.size(); ++i) {
        auto prepare = request_object("PREPARE_DEPLOYMENT", "prepare-" + std::to_string(i));
        prepare["deployment"] = json::object{
            {"deployment_id", result.deployment_id},
            {"revision", result.revision},
            {"base_revision", active[i]},
        };
        try {
            if (configuration_text.size() > limits[i].max_configuration_bytes) {
                transfer(i);
                prepare["deployment"].as_object()["configuration_transfer_id"] = transfer_id;
            } else {
                prepare["deployment"].as_object()["configuration"] = configuration;
            }
            const auto response = request(targets[i], prepare);
            if (string_of(response, "prepare_status") == "READY") {
                tokens[i] = string_of(response, "prepare_token");
                result.nodes[i].status = "ready";
            } else {
                result.nodes[i].status = string_of(response, "type") == "ERROR" ? "error" : "not_ready";
                result.nodes[i].message = describe(response);
                result.errors.push_back(targets[i].endpoint + ": " + result.nodes[i].message);
            }
        } catch (const std::exception& ex) {
            result.nodes[i].message = ex.what();
            result.errors.push_back(targets[i].endpoint + ": " + ex.what());
        }
    }
    auto token_request = [&](const char* type, const std::size_t i) {
        auto message = request_object(type, std::string(type) + "-" + std::to_string(i));
        message["deployment_id"] = result.deployment_id;
        message["revision"] = result.revision;
        message["prepare_token"] = tokens[i];
        return message;
    };
    if (!result.errors.empty()) {
        for (std::size_t i = 0; i < targets.size(); ++i) {
            if (!tokens[i].empty()) {
                try {
                    static_cast<void>(request(targets[i], token_request("ABORT_DEPLOYMENT", i)));
                } catch (const std::exception&) {
                    // The preparation expires on its own.
                }
            }
        }
        return result;
    }

    // One activation moment for every node, late enough for the last commit to arrive.
    const auto delay = options.activation_delay.value_or(std::min<std::chrono::milliseconds>(
        std::chrono::milliseconds(250) + std::chrono::duration_cast<std::chrono::milliseconds>(4 * round_trips), std::chrono::seconds(10)));
    if (delay.count() > 0) {
        result.activate_at_ns = clock::utc_now_ns() + std::chrono::duration_cast<std::chrono::nanoseconds>(delay).count();
    }
    for (std::size_t i = 0; i < targets.size(); ++i) {
        try {
            auto commit = token_request("COMMIT_DEPLOYMENT", i);
            if (result.activate_at_ns) {
                commit["activate_at_ns"] = *result.activate_at_ns;
            }
            const auto response = request(targets[i], commit);
            if (result.activate_at_ns && clock::utc_now_ns() > *result.activate_at_ns) {
                // The node starts late and catches up on the grid.
                result.nodes[i].message = "committed " + std::to_string((clock::utc_now_ns() - *result.activate_at_ns) / 1'000'000) +
                                          " ms after activate_at; the node catches up";
            }
            if (const auto* committed = response.if_contains("committed"); committed && committed->is_bool() && committed->as_bool()) {
                result.nodes[i].status = "committed";
            } else {
                result.nodes[i].status = "error";
                result.nodes[i].message = describe(response);
                result.errors.push_back(targets[i].endpoint + ": commit failed: " + result.nodes[i].message);
            }
        } catch (const std::exception& ex) {
            result.nodes[i].status = "error";
            result.nodes[i].message = ex.what();
            result.errors.push_back(targets[i].endpoint + ": commit failed: " + ex.what());
        }
    }
    result.committed = result.errors.empty();
    return result;
}

} // namespace s7::deployment
