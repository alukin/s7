// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/diagram_deployment.hpp"

#include <algorithm>
#include <numeric>
#include <queue>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include "s7/schema_library.hpp"
#include "s7/validation.hpp"
#include "s7/type_inference.hpp"
#include "s7/resampler.hpp"

namespace s7::deployment {

namespace json = boost::json;

namespace {

struct BoundaryType {
    BoundaryKind kind;
    bool sink;
};

auto boundary_type(const std::string_view type) -> std::optional<BoundaryType>
{
    if (type == "NetSink") return BoundaryType{BoundaryKind::Packet, true};
    if (type == "NetSource") return BoundaryType{BoundaryKind::Packet, false};
    if (type == "NetFrameSink") return BoundaryType{BoundaryKind::Frame, true};
    if (type == "NetFrameSource") return BoundaryType{BoundaryKind::Frame, false};
    if (type == "NetArraySink") return BoundaryType{BoundaryKind::Array, true};
    if (type == "NetArraySource") return BoundaryType{BoundaryKind::Array, false};
    return std::nullopt;
}

// Parameters both ends of a pair must agree on, when both set them.
auto shared_parameters(const BoundaryKind kind) -> std::vector<const char*>
{
    switch (kind) {
    case BoundaryKind::Packet: return {"type", "max_elements_per_packet", "sample_rate", "timestamps"};
    case BoundaryKind::Frame: return {"type", "channels", "frame_rate", "encoding", "max_frames_per_packet"};
    case BoundaryKind::Array: return {"type", "shape", "max_arrays_per_packet", "sample_rate"};
    }
    return {};
}

auto string_field(const json::object& object, const char* key, const std::string& what) -> std::string
{
    const auto* value = object.if_contains(key);
    if (!value || !value->is_string()) {
        throw std::invalid_argument(what + ": '" + key + "' must be a string.");
    }
    return std::string(value->as_string());
}

auto index_field(const json::object& object, const char* key, const std::string& what) -> std::size_t
{
    const auto* value = object.if_contains(key);
    if (!value || !(value->is_int64() || value->is_uint64()) || (value->is_int64() && value->as_int64() < 0)) {
        throw std::invalid_argument(what + ": '" + key + "' must be a non-negative integer.");
    }
    return static_cast<std::size_t>(value->to_number<std::uint64_t>());
}

auto u32_field(const json::object& object, const char* key, const std::uint32_t fallback) -> std::uint32_t
{
    const auto* value = object.if_contains(key);
    if (!value) {
        return fallback;
    }
    if (!(value->is_int64() || value->is_uint64()) || (value->is_int64() && value->as_int64() <= 0)) {
        throw std::invalid_argument(std::string("stream: '") + key + "' must be a positive integer.");
    }
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(value->to_number<std::uint64_t>(), UINT32_MAX));
}

auto endpoint_from_json(const json::value& value, const std::string& what) -> StreamEndpoint
{
    if (!value.is_object()) {
        throw std::invalid_argument(what + " must be an object.");
    }
    const auto& object = value.as_object();
    return StreamEndpoint{string_field(object, "node_uuid", what), string_field(object, "element", what),
                          index_field(object, "port", what)};
}

auto endpoint_to_json(const StreamEndpoint& endpoint) -> json::object
{
    return json::object{{"node_uuid", endpoint.node_uuid}, {"element", endpoint.element}, {"port", endpoint.port}};
}

struct Connection {
    std::string from_element;
    std::size_t from_port{};
    std::string to_element;
    std::size_t to_port{};
};

auto connections_of(const json::object& schema) -> std::vector<Connection>
{
    std::vector<Connection> result;
    if (const auto* connections = schema.if_contains("connections")) {
        if (!connections->is_array()) {
            throw std::invalid_argument("schema: 'connections' must be an array.");
        }
        for (const auto& value : connections->as_array()) {
            if (!value.is_object()) {
                throw std::invalid_argument("schema: a connection must be an object.");
            }
            const auto& c = value.as_object();
            result.push_back(Connection{string_field(c, "from_element", "connection"), index_field(c, "from_port", "connection"),
                                        string_field(c, "to_element", "connection"), index_field(c, "to_port", "connection")});
        }
    }
    return result;
}

auto elements_of(const json::object& schema) -> const json::array&
{
    static const json::array empty;
    const auto* elements = schema.if_contains("elements");
    if (!elements) {
        return empty;
    }
    if (!elements->is_array()) {
        throw std::invalid_argument("schema: 'elements' must be an array.");
    }
    return elements->as_array();
}

// element id -> node_uuid ("" when unplaced)
auto placement_of(const json::object& schema) -> std::unordered_map<std::string, std::string>
{
    std::unordered_map<std::string, std::string> placement;
    for (const auto& value : elements_of(schema)) {
        if (!value.is_object()) {
            throw std::invalid_argument("schema: an element must be an object.");
        }
        const auto& element = value.as_object();
        const auto id = string_field(element, "id", "element");
        const auto* node = element.if_contains("node");
        placement[id] = node && node->is_string() ? std::string(node->as_string()) : std::string{};
    }
    return placement;
}

auto connection_name(const Connection& c) -> std::string
{
    return c.from_element + ":" + std::to_string(c.from_port) + " -> " + c.to_element + ":" + std::to_string(c.to_port);
}


auto connection_json(const std::string& from, const std::size_t from_port, const std::string& to, const std::size_t to_port)
    -> json::object
{
    return json::object{{"from_element", from}, {"from_port", from_port}, {"to_element", to}, {"to_port", to_port}};
}

// A stream end element with the stream's timing parameters.


// Each node can check the distributed serial-order/stream wait graph without
// loading plugins that exist only on other nodes. Its compiler separately
// verifies membership and real local dependencies.
void validate_schedule(const json::object& diagram)
{
    const auto& schedule = diagram.at("causal_schedule");
    if (!schedule.is_object()) throw std::invalid_argument("causal_schedule must be an object.");
    const auto& fields = schedule.as_object();
    const auto* version = fields.if_contains("version");
    if (!version || !(version->is_int64() || version->is_uint64()) || version->to_number<std::int64_t>() != 1)
        throw std::invalid_argument("Unsupported causal_schedule version.");
    const auto* nodes = fields.if_contains("nodes");
    if (!nodes || !nodes->is_object()) throw std::invalid_argument("causal_schedule.nodes must be an object.");
    const auto placed = placed_nodes(diagram);
    if (nodes->as_object().size() != placed.size()) throw std::invalid_argument("causal_schedule node membership mismatch.");
    using Key = std::pair<std::string, std::string>;
    std::map<Key, std::size_t> indexes;
    std::vector<std::vector<std::size_t>> next;
    std::vector<std::size_t> degree;
    const auto add_edge = [&](const Key& from, const Key& to) {
        if (!indexes.contains(from) || !indexes.contains(to)) throw std::invalid_argument("causal_schedule is missing a stream endpoint.");
        next[indexes.at(from)].push_back(indexes.at(to)); ++degree[indexes.at(to)];
    };
    for (const auto& node : placed) {
        const auto* order = nodes->as_object().if_contains(node);
        if (!order || !order->is_array()) throw std::invalid_argument("causal_schedule has no order for node " + node);
        std::optional<Key> previous;
        for (const auto& id : order->as_array()) {
            if (!id.is_string()) throw std::invalid_argument("causal_schedule element IDs must be strings.");
            Key key{node, std::string(id.as_string())};
            if (!indexes.emplace(key, indexes.size()).second) throw std::invalid_argument("Duplicate causal_schedule element: " + key.second);
            next.emplace_back(); degree.push_back(0);
            if (previous) add_edge(*previous, key);
            previous = std::move(key);
        }
    }
    for (const auto& pair : explicit_boundaries(diagram)) {
        for (const auto& consumer : pair.consumers)
            add_edge({pair.producer.node_uuid, pair.producer.element}, {consumer.node_uuid, consumer.element});
    }
    std::queue<std::size_t> ready;
    for (std::size_t i = 0; i < degree.size(); ++i) if (!degree[i]) ready.push(i);
    std::size_t count = 0;
    while (!ready.empty()) {
        const auto n = ready.front(); ready.pop(); ++count;
        for (const auto child : next[n]) if (--degree[child] == 0) ready.push(child);
    }
    if (count != degree.size()) throw std::invalid_argument("causal_schedule introduces a cross-node wait cycle.");
}

} // namespace

auto parse_runtime_nodes(const json::object& diagram) -> std::vector<RuntimeNode>
{
    std::vector<RuntimeNode> nodes;
    if (const auto* list = diagram.if_contains("runtime_nodes")) {
        if (!list->is_array()) {
            throw std::invalid_argument("'runtime_nodes' must be an array.");
        }
        for (const auto& value : list->as_array()) {
            if (!value.is_object()) {
                throw std::invalid_argument("runtime_nodes: an entry must be an object.");
            }
            const auto& node = value.as_object();
            RuntimeNode entry{string_field(node, "node_uuid", "runtime node"), {}, {}};
            if (const auto* name = node.if_contains("name"); name && name->is_string()) {
                entry.name = std::string(name->as_string());
            }
            if (const auto* endpoint = node.if_contains("endpoint"); endpoint && endpoint->is_string()) {
                entry.endpoint = std::string(endpoint->as_string());
            }
            if (node.contains("data_endpoint") || node.contains("data_security")) {
                entry.data_endpoint = string_field(node, "data_endpoint", "runtime node");
                entry.data_security = string_field(node, "data_security", "runtime node");
                const auto url = transport::parse_ws_url(entry.data_endpoint);
                if (entry.data_security != "mtls" && entry.data_security != "trusted_plaintext") {
                    throw std::invalid_argument("runtime node data_security must be 'mtls' or 'trusted_plaintext'.");
                }
                if (url.secure != (entry.data_security == "mtls")) {
                    throw std::invalid_argument("runtime node data_endpoint scheme conflicts with data_security.");
                }
            }
            if (node.contains("receive_from")) {
                entry.receive_from = string_field(node, "receive_from", "runtime node");
                if (entry.receive_from.empty()) throw std::invalid_argument("receive_from requires a frame source ID.");
            }
            nodes.push_back(std::move(entry));
        }
    }
    return nodes;
}

auto parse_streams(const json::object& diagram) -> std::vector<StreamDescriptor>
{
    std::vector<StreamDescriptor> streams;
    const auto* list = diagram.if_contains("streams");
    if (!list) {
        return streams;
    }
    if (!list->is_array()) {
        throw std::invalid_argument("'streams' must be an array.");
    }
    for (const auto& value : list->as_array()) {
        if (!value.is_object()) {
            throw std::invalid_argument("streams: an entry must be an object.");
        }
        const auto& object = value.as_object();
        StreamDescriptor stream;
        stream.stream_id = wire::parse_stream_id(string_field(object, "stream_id", "stream"));
        const auto what = "stream " + wire::to_string(stream.stream_id);
        stream.producer = endpoint_from_json(object.contains("producer") ? object.at("producer") : json::value{}, what + " producer");
        const auto* consumers = object.if_contains("consumers");
        if (!consumers || !consumers->is_array() || consumers->as_array().empty()) {
            throw std::invalid_argument(what + ": 'consumers' must be a non-empty array.");
        }
        for (const auto& consumer : consumers->as_array()) {
            stream.consumers.push_back(endpoint_from_json(consumer, what + " consumer"));
        }
        stream.data_type = parse_signal_type(string_field(object, "data_type", what));
        stream.max_elements_per_packet = u32_field(object, "max_elements_per_packet", stream.max_elements_per_packet);
        stream.max_batch_latency_ms = u32_field(object, "max_batch_latency_ms", stream.max_batch_latency_ms);
        if (const auto* log = object.if_contains("send_log")) {
            if (!log->is_object()) {
                throw std::invalid_argument(what + ": 'send_log' must be an object.");
            }
            stream.send_log_max_packets = u32_field(log->as_object(), "max_packets", stream.send_log_max_packets);
            stream.max_block_ms = u32_field(log->as_object(), "max_block_ms", stream.max_block_ms);
        }
        stream.max_wait_ms = u32_field(object, "max_wait_ms", stream.max_wait_ms);
        if (object.contains("max_latency_ms")) {
            stream.max_latency_ms = u32_field(object, "max_latency_ms", 0);
        }
        if (const auto* rate = object.if_contains("sample_rate")) {
            if (!rate->is_object()) {
                throw std::invalid_argument(what + ": 'sample_rate' must be an object.");
            }
            const auto& fields = rate->as_object();
            stream.sample_rate = stream::SampleRate{index_field(fields, "numerator", what + " sample_rate"),
                                                    index_field(fields, "denominator", what + " sample_rate")};
            if (stream.sample_rate->numerator == 0 || stream.sample_rate->denominator == 0) {
                throw std::invalid_argument(what + ": 'sample_rate' must be positive.");
            }
        }
        const auto* timestamps = object.if_contains("timestamps");
        if (!timestamps || !timestamps->is_array() || timestamps->as_array().empty()) {
            throw std::invalid_argument(what + ": 'timestamps' must declare at least one timestamp role.");
        }
        for (const auto& value : timestamps->as_array()) {
            if (!value.is_object()) {
                throw std::invalid_argument(what + ": a timestamp declaration must be an object.");
            }
            stream.timestamps.push_back(TimestampDeclaration{wire::parse_timestamp_role(string_field(value.as_object(), "role", what)),
                                                             string_field(value.as_object(), "clock_domain", what)});
        }
        if (!std::ranges::is_sorted(stream.timestamps, {}, &TimestampDeclaration::role) ||
            std::ranges::adjacent_find(stream.timestamps, {}, &TimestampDeclaration::role) != stream.timestamps.end()) {
            throw std::invalid_argument(what + ": timestamp roles must be distinct and in ascending role order.");
        }
        streams.push_back(std::move(stream));
    }
    return streams;
}

auto to_json(const StreamDescriptor& stream) -> json::object
{
    json::array consumers;
    for (const auto& consumer : stream.consumers) {
        consumers.push_back(endpoint_to_json(consumer));
    }
    json::array timestamps;
    for (const auto& declaration : stream.timestamps) {
        timestamps.push_back(json::object{{"role", wire::to_string(declaration.role)}, {"clock_domain", declaration.clock_domain}});
    }
    json::object out{
        {"stream_id", wire::to_string(stream.stream_id)},
        {"producer", endpoint_to_json(stream.producer)},
        {"consumers", std::move(consumers)},
        {"data_type", std::string(signal_type_name(stream.data_type))},
        {"max_elements_per_packet", stream.max_elements_per_packet},
        {"max_batch_latency_ms", stream.max_batch_latency_ms},
        {"send_log", json::object{{"max_packets", stream.send_log_max_packets}, {"max_block_ms", stream.max_block_ms}}},
        {"max_wait_ms", stream.max_wait_ms},
    };
    if (stream.sample_rate) {
        out["sample_rate"] = json::object{{"numerator", stream.sample_rate->numerator}, {"denominator", stream.sample_rate->denominator}};
    }
    out["timestamps"] = std::move(timestamps);
    if (stream.max_latency_ms) {
        out["max_latency_ms"] = *stream.max_latency_ms;
    }
    return out;
}

auto model_time_step_ns(const json::object& diagram) -> std::optional<std::int64_t>
{
    const auto rate = model_time_rate(diagram);
    return rate ? std::optional{rate->step_time_ns(1)} : std::nullopt;
}

auto model_time_rate(const json::object& diagram) -> std::optional<Rate>
{
    const auto* dt = diagram.if_contains("dt");
    if (!dt || dt->is_null()) return std::nullopt;
    if (!dt->is_number()) throw std::invalid_argument("'dt' must be a positive number of seconds.");
    return Rate::from_seconds(dt->to_number<double>());
}


auto diagram_schema(const json::object& diagram) -> const json::object&
{
    if (const auto* schema = diagram.if_contains("schema")) {
        if (!schema->is_object()) {
            throw std::invalid_argument("'schema' must be an object.");
        }
        return schema->as_object();
    }
    return diagram;
}

namespace {

void copy_model_time_step(const json::object& diagram, const json::object& schema, json::object& target)
{
    const auto* step = diagram.if_contains("dt");
    if (!step || step->is_null()) step = schema.if_contains("dt");
    if (step && !step->is_null()) target["dt"] = *step;
    else target.erase("dt");
}

} // namespace

auto placed_nodes(const json::object& diagram) -> std::vector<std::string>
{
    std::vector<std::string> nodes;
    for (const auto& value : elements_of(diagram_schema(diagram))) {
        if (const auto* node = value.is_object() ? value.as_object().if_contains("node") : nullptr; node && node->is_string()) {
            const std::string uuid(node->as_string());
            if (std::ranges::find(nodes, uuid) == nodes.end()) {
                nodes.push_back(uuid);
            }
        }
    }
    return nodes;
}

void validate_receive_input(const RuntimeNode& node, const std::vector<BoundaryPair>& pairs)
{
    if (node.receive_from.empty()) return;
    for (const auto& pair : pairs) {
        if (pair.kind != BoundaryKind::Frame) continue;
        for (const auto& end : pair.consumers) {
            if (end.node_uuid != node.node_uuid || end.element != node.receive_from) continue;
            if (end.latency_samples != 0)
                throw std::invalid_argument("receive_from requires latency_samples = 0 on '" + end.element + "'.");
            return;
        }
    }
    throw std::invalid_argument("receive_from must identify a paired NetFrameSource on node " + node.node_uuid + ".");
}

auto check_network_boundaries(const json::object& diagram) -> std::vector<std::string>
{
    std::vector<std::string> errors;
    try {
        static_cast<void>(model_time_rate(diagram));
    } catch (const std::exception& ex) {
        return {ex.what()};
    }
    std::unordered_map<std::string, std::string> placement;
    std::vector<Connection> connections;
    std::set<std::string> known_nodes;
    try {
        const auto& schema = diagram_schema(diagram);
        placement = placement_of(schema);
        connections = connections_of(schema);
        for (const auto& node : parse_runtime_nodes(diagram)) known_nodes.insert(node.node_uuid);
    } catch (const std::exception& ex) {
        return {ex.what()};
    }
    if (const auto* streams = diagram.if_contains("streams"); streams && !(streams->is_array() && streams->as_array().empty())) {
        errors.push_back("The diagram has a 'streams' list: deployment no longer generates network streams. Place NetSink / "
                         "NetSource (or frame / array) boundary elements explicitly; tools/update_diagrams.py migrates the file.");
    }
    for (const auto& [element, node] : placement) {
        if (node.empty()) {
            errors.push_back("Element '" + element + "' is not placed on a node.");
        } else if (!known_nodes.contains(node)) {
            errors.push_back("Element '" + element + "' is placed on node " + node + ", which is not in 'runtime_nodes'.");
        }
    }
    // Network communication is explicit (S7_Architecture_Overview.md): a wire never crosses nodes.
    for (const auto& c : connections) {
        const auto from = placement.find(c.from_element);
        const auto to = placement.find(c.to_element);
        if (from == placement.end() || to == placement.end()) {
            errors.push_back("Connection " + connection_name(c) + " refers to an unknown element.");
        } else if (!from->second.empty() && !to->second.empty() && from->second != to->second) {
            errors.push_back("Connection " + connection_name(c) + " crosses nodes (" + from->second + " -> " + to->second +
                             "): place a network boundary there, a NetSink (or NetFrameSink / NetArraySink) on the first "
                             "node and a NetSource with the same stream_id on the second (Studio: Insert Network Boundary "
                             "on the wire; s7ctl insert-boundaries).");
        }
    }
    try {
        const auto pairs = explicit_boundaries(diagram);
        for (const auto& node : parse_runtime_nodes(diagram)) validate_receive_input(node, pairs);
    } catch (const std::exception& ex) {
        errors.push_back(ex.what());
    }
    return errors;
}

namespace {

struct OutputDescriptor {
    SignalType type;
    std::optional<ArrayDescriptor> array;
};

auto resolve_outputs(const json::object& definition, const ElementRegistry& registry)
    -> std::unordered_map<std::string, std::vector<OutputDescriptor>>
{
    const auto schema = SchemaLibraryLoader::build_schema(definition, registry);
    auto flattened = detail::flatten_schema(schema, true);
    if (!flattened.errors.empty()) throw std::invalid_argument(flattened.errors.front());
    const auto& flat = *flattened.schema;
    auto resolved = TypeResolver::resolve(flat);
    if (!resolved.ok()) throw std::invalid_argument(resolved.errors.front());

    std::unordered_map<std::string, std::vector<OutputDescriptor>> outputs;
    for (std::size_t index = 0; index < flat.elements().size(); ++index) {
        const auto& spec = flat.elements()[index];
        auto element = resolved.instances[index] ? std::move(resolved.instances[index]) : resolved.factories[index]();
        auto& ports = outputs[spec.id];
        for (const auto& port : element->output_ports()) {
            const auto* shape = port.array_descriptor;
            if (spec.array_metadata) {
                const auto& declared = spec.array_metadata->output_ports[port.index].array;
                if (declared) shape = &*declared;
            }
            ports.push_back({port.type, shape ? std::optional{*shape} : std::nullopt});
        }
    }
    for (const auto& [id, aliases] : flattened.nested_outputs) {
        auto& ports = outputs[id];
        for (const auto& alias : aliases) ports.push_back(outputs.at(alias).front());
    }
    return outputs;
}

} // namespace

auto insert_network_boundaries(json::object& diagram, const ConnectionFilter& selected, const ElementRegistry& registry)
    -> BoundaryInsertion
{
    BoundaryInsertion result;
    std::unordered_map<std::string, std::string> placement;
    std::vector<Connection> connections;
    std::vector<StreamDescriptor> previous;
    std::optional<Rate> rate;
    try {
        rate = model_time_rate(diagram);
        previous = parse_streams(diagram);
        const auto& schema = diagram_schema(diagram);
        placement = placement_of(schema);
        connections = connections_of(schema);
    } catch (const std::exception& ex) {
        result.errors.push_back(ex.what());
        return result;
    }

    // Producing ports with consumers on other nodes, in connection order.
    struct Producer {
        std::string element;
        std::size_t port{};
        std::string node;
        std::vector<std::string> consumer_nodes; // first appearance order
        OutputDescriptor output{SignalType::F64, std::nullopt};
    };
    std::vector<Producer> producers;
    std::vector<bool> replaced(connections.size(), false);
    for (std::size_t i = 0; i < connections.size(); ++i) {
        const auto& c = connections[i];
        const auto from = placement.find(c.from_element);
        const auto to = placement.find(c.to_element);
        if (from == placement.end() || to == placement.end()) {
            result.errors.push_back("Connection " + connection_name(c) + " refers to an unknown element.");
            continue;
        }
        if (from->second.empty() || to->second.empty() || from->second == to->second ||
            (selected && !selected(c.from_element, c.from_port, c.to_element, c.to_port))) {
            continue;
        }
        replaced[i] = true;
        auto it = std::ranges::find_if(producers, [&](const Producer& p) { return p.element == c.from_element && p.port == c.from_port; });
        if (it == producers.end()) {
            producers.push_back(Producer{c.from_element, c.from_port, from->second, {}});
            it = std::prev(producers.end());
        }
        if (std::ranges::find(it->consumer_nodes, to->second) == it->consumer_nodes.end()) {
            it->consumer_nodes.push_back(to->second);
        }
    }
    if (!result.errors.empty()) {
        return result;
    }

    if (producers.empty() && !diagram.contains("streams")) return result;

    try {
        if (!producers.empty()) {
            const auto outputs = resolve_outputs(diagram_schema(diagram), registry);
            for (auto& producer : producers) {
                const auto found = outputs.find(producer.element);
                if (found == outputs.end() || producer.port >= found->second.size())
                    throw std::invalid_argument("The type of " + producer.element + ":" + std::to_string(producer.port) + " is not known.");
                producer.output = found->second[producer.port];
                if (producer.output.array &&
                    (producer.output.array->mjpeg() || producer.output.array->rank() == 0 ||
                     producer.output.array->byte_size() > wire::kMaxPayloadBytes))
                    throw std::invalid_argument("The array at " + producer.element + ":" + std::to_string(producer.port) +
                                                " cannot be sent as a whole numeric array in one network packet.");
            }
        }
    } catch (const std::exception& ex) {
        result.errors.push_back(ex.what());
        return result;
    }

    std::unordered_set<std::string> ids;
    for (const auto& [id, _] : placement) ids.insert(id);
    const auto unique_id = [&](std::string id) {
        if (ids.contains(id)) {
            std::size_t n = 2;
            while (ids.contains(id + "_" + std::to_string(n))) ++n;
            id += "_" + std::to_string(n);
        }
        ids.insert(id);
        return id;
    };
    std::map<std::string, std::size_t> node_index;
    try {
        for (const auto& node : parse_runtime_nodes(diagram)) node_index.emplace(node.node_uuid, node_index.size() + 1);
    } catch (const std::exception&) {
        // Unknown nodes are reported by check_network_boundaries; names fall back to a counter.
    }

    std::unordered_map<std::string, const json::object*> existing_elements;
    std::unordered_map<std::string, wire::StreamId> existing_streams;
    try {
        for (const auto& value : diagram_schema(diagram).at("elements").as_array()) {
            const auto& element = value.as_object();
            const auto id = std::string(element.at("id").as_string());
            existing_elements.emplace(id, &element);
            const auto* type = element.if_contains("type");
            if (!type || !type->is_string() || !boundary_type(type->as_string())) continue;
            const auto* params = element.if_contains("params");
            const auto* stream = params && params->is_object() ? params->as_object().if_contains("stream_id") : nullptr;
            if (stream && stream->is_string())
                existing_streams.emplace(id, wire::parse_stream_id(std::string(stream->as_string())));
        }
    } catch (const std::exception& ex) {
        return {.errors = {ex.what()}};
    }
    auto copy = diagram;
    auto& schema = copy.contains("schema") ? copy["schema"].as_object() : copy;
    auto& elements = schema["elements"].as_array();
    json::array kept;
    for (std::size_t i = 0; i < connections.size(); ++i) {
        if (!replaced[i]) kept.push_back(schema.at("connections").as_array()[i]);
    }
    const auto add_connection = [&](const std::string& from, std::size_t output, const std::string& to, std::size_t input) {
        kept.push_back(connection_json(from, output, to, input));
        result.added_connections.push_back({from, output, to, input});
    };
    std::unordered_set<std::string> reused;
    std::vector<std::string> sources;
    for (const auto& producer : producers) {
        const auto kind = producer.output.array ? BoundaryKind::Array : BoundaryKind::Packet;
        const auto* sink_type = producer.output.array ? "NetArraySink" : "NetSink";
        const auto* source_type = producer.output.array ? "NetArraySource" : "NetSource";
        StreamDescriptor stream;
        stream.stream_id = wire::random_stream_id();
        if (rate) {
            stream.sample_rate = stream::SampleRate{rate->numerator, rate->denominator};
            stream.timestamps = {{wire::TimestampRole::ModelTime, "model"}};
        } else {
            stream.timestamps = {{wire::TimestampRole::ProcessingTime, "utc"}};
        }
        for (const auto& old : previous) {
            if (old.producer.element == producer.element && old.producer.port == producer.port &&
                old.producer.node_uuid == producer.node && old.data_type == producer.output.type &&
                !reused.contains(wire::to_string(old.stream_id))) {
                stream = old; // the saved stream keeps its id and settings
                reused.insert(wire::to_string(old.stream_id));
                break;
            }
        }
        json::array roles;
        for (const auto& declaration : stream.timestamps) roles.emplace_back(wire::to_string(declaration.role));
        json::object shared{{"stream_id", wire::to_string(stream.stream_id)},
                            {"type", std::string(signal_type_name(producer.output.type))}};
        if (const auto& descriptor = producer.output.array) {
            json::array shape;
            for (const auto extent : descriptor->extents()) shape.emplace_back(extent);
            shared["shape"] = std::move(shape);
        } else {
            shared["max_elements_per_packet"] = stream.max_elements_per_packet;
            shared["timestamps"] = std::move(roles);
        }
        if (stream.sample_rate) {
            shared["sample_rate"] = json::array{stream.sample_rate->numerator, stream.sample_rate->denominator};
        }

        const auto base = producer.element + (producer.port == 0 ? std::string{} : "_" + std::to_string(producer.port));
        const json::object* existing_sink = nullptr;
        for (const auto& c : connections) {
            if (c.from_element != producer.element || c.from_port != producer.port || c.to_port != 0 ||
                placement.at(c.to_element) != producer.node) continue;
            const auto* element = existing_elements.at(c.to_element);
            const auto* type = element->if_contains("type");
            if (!type || *type != sink_type) continue;
            if (existing_sink)
                return {.errors = {"Several network sinks already use output " + base + "."}};
            existing_sink = element;
        }
        if (existing_sink) {
            const auto id = existing_streams.find(std::string(existing_sink->at("id").as_string()));
            if (id == existing_streams.end())
                return {.errors = {"The existing network sink for " + base + " needs a stream_id."}};
            stream.stream_id = id->second;
            const auto& saved = existing_sink->at("params").as_object();
            shared = {{"stream_id", wire::to_string(stream.stream_id)}};
            for (const auto* key : shared_parameters(kind)) {
                if (const auto* value = saved.if_contains(key)) shared[key] = *value;
            }
        } else {
            auto sink_params = shared;
            sink_params["max_batch_latency_ms"] = stream.max_batch_latency_ms;
            sink_params["send_log_max_packets"] = stream.send_log_max_packets;
            sink_params["max_block_ms"] = stream.max_block_ms;
            const auto sink = unique_id(base + "_send");
            elements.push_back(json::object{{"id", sink}, {"type", sink_type}, {"node", producer.node}, {"params", std::move(sink_params)}});
            add_connection(producer.element, producer.port, sink, 0);
            result.inserted.push_back(sink);
        }
        for (const auto& node : producer.consumer_nodes) {
            std::string source;
            for (const auto& [element_id, element] : existing_elements) {
                const auto* type = element->if_contains("type");
                if (!type || *type != source_type || placement.at(element_id) != node) continue;
                const auto id = existing_streams.find(element_id);
                if (id != existing_streams.end() && id->second == stream.stream_id) {
                    if (!source.empty())
                        return {.errors = {"Several network sources for output " + base + " are placed on " + node + "."}};
                    source = element_id;
                }
            }
            if (source.empty()) {
                auto source_params = shared;
                source_params["max_wait_ms"] = stream.max_wait_ms;
                if (kind == BoundaryKind::Packet && stream.max_latency_ms) source_params["max_latency_ms"] = *stream.max_latency_ms;
                const auto suffix = node_index.contains(node) ? "_" + std::to_string(node_index.at(node)) : std::string{};
                source = unique_id(base + "_receive" + suffix);
                elements.push_back(json::object{{"id", source}, {"type", source_type}, {"node", node}, {"params", std::move(source_params)}});
                sources.push_back(source);
            }
            for (std::size_t i = 0; i < connections.size(); ++i) {
                const auto& c = connections[i];
                if (replaced[i] && c.from_element == producer.element && c.from_port == producer.port && placement.at(c.to_element) == node) {
                    add_connection(source, 0, c.to_element, c.to_port);
                }
            }
        }
    }
    schema["connections"] = std::move(kept);
    copy.erase("streams");
    result.inserted.insert(result.inserted.end(), sources.begin(), sources.end());
    diagram = std::move(copy);
    return result;
}

auto extract_node_schema(const json::object& diagram, const std::string_view node_uuid) -> json::object
{
    const auto& schema = diagram_schema(diagram);
    const auto placement = placement_of(schema);
    if (const auto* streams = diagram.if_contains("streams"); streams && !(streams->is_array() && streams->as_array().empty())) {
        throw std::invalid_argument("The diagram has a 'streams' list: generated network streams are no longer supported; "
                                    "place NetSink / NetSource elements explicitly (tools/update_diagrams.py migrates).");
    }
    const auto on_node = [&](const std::string& element) {
        const auto it = placement.find(element);
        return it != placement.end() && it->second == node_uuid;
    };

    json::object fragment;
    const auto* name = schema.if_contains("name");
    fragment["name"] = (name && name->is_string() ? std::string(name->as_string()) : std::string("diagram")) + "@" +
                       std::string(node_uuid);
    copy_model_time_step(diagram, schema, fragment);
    // Explicit boundaries on this node: the pairing names their peers
    // (producer_node / consumer_nodes are set by deployment, never inserted elements).
    std::unordered_map<std::string, json::value> sink_consumers, source_producer;
    for (const auto& pair : explicit_boundaries(diagram)) {
        json::array nodes;
        for (const auto& consumer : pair.consumers) {
            nodes.emplace_back(consumer.node_uuid);
            source_producer[consumer.element] = json::value(pair.producer.node_uuid);
        }
        sink_consumers[pair.producer.element] = std::move(nodes);
    }
    json::array elements;
    for (const auto& value : elements_of(schema)) {
        auto element = value.as_object();
        const auto id = string_field(element, "id", "element");
        if (on_node(id)) {
            element.erase("node");
            const auto complete = [&](const auto& table, const char* key) {
                if (const auto it = table.find(id); it != table.end()) {
                    auto& params = element["params"].is_object() ? element["params"].as_object() : element["params"].emplace_object();
                    params[key] = it->second; // set by deployment: a value in the diagram is overwritten
                }
            };
            complete(sink_consumers, "consumer_nodes");
            complete(source_producer, "producer_node");
            elements.push_back(std::move(element));
        }
    }
    json::array connections;

    for (const auto& c : connections_of(schema)) {
        const bool from_here = on_node(c.from_element);
        const bool to_here = on_node(c.to_element);
        if (from_here && to_here) {
            connections.push_back(connection_json(c.from_element, c.from_port, c.to_element, c.to_port));
        } else if (from_here || to_here) {
            throw std::invalid_argument("Connection " + connection_name(c) +
                                        " crosses nodes: network communication needs explicit NetSink / NetSource elements.");
        }
    }
    fragment["elements"] = std::move(elements);
    fragment["connections"] = std::move(connections);
    if (const auto* schedule = diagram.if_contains("causal_schedule")) {
        validate_schedule(diagram);
        const auto& fields = schedule->as_object();
        const auto* nodes = fields.if_contains("nodes");
        if (!nodes || !nodes->is_object()) throw std::invalid_argument("causal_schedule.nodes must be an object.");
        const auto* order = nodes->as_object().if_contains(node_uuid);
        if (!order || !order->is_array()) throw std::invalid_argument("causal_schedule has no element order for node " + std::string(node_uuid));
        for (const auto& id : order->as_array())
            if (!id.is_string()) throw std::invalid_argument("causal_schedule element IDs must be strings.");
        fragment["causal_order"] = *order;
    }
    return fragment;
}

namespace {

// A boundary parameter as the element will run with it: the diagram's value, or
// the registered metadata default; null when neither gives one.
auto effective_parameter(const std::string& element_type, const json::object& params, const char* name) -> json::value
{
    if (const auto* value = params.if_contains(name); value && !value->is_null()) return *value;
    if (const auto* descriptor = ElementRegistry::instance().find(element_type)) {
        for (const auto& spec : descriptor->metadata().parameters) {
            if (spec.name == name) return spec.default_value;
        }
    }
    return nullptr;
}

} // namespace

auto plan_deployment(json::object& diagram, const ElementRegistry& registry) -> std::vector<std::string>
{
    auto errors = check_network_boundaries(diagram);
    if (!errors.empty()) return errors;
    return plan_causal_schedule(diagram, registry);
}

auto plan_causal_schedule(json::object& diagram, const ElementRegistry& registry) -> std::vector<std::string>
{
    try {
        auto candidate = diagram;
        candidate.erase("causal_schedule"); // derive afresh, never trust a stale caller-supplied plan
        const auto& graph = diagram_schema(candidate);
        auto definition = graph;
        copy_model_time_step(candidate, graph, definition);
        const auto schema = SchemaLibraryLoader::build_schema(definition, registry);
        const auto rate = schema.rate();
        // Registered array elements are admitted, as each node's compiler admits them.
        auto whole = rate ? detail::check_local_schema(schema) : detail::check_local_schema_structure(schema);
        if (!whole.errors.empty()) {
            auto errors = whole.errors;
            for (auto& error : errors) error = "Diagram validation: " + error;
            return errors;
        }
        const auto pairs = explicit_boundaries(candidate);
        if (pairs.empty()) {
            diagram = std::move(candidate);
            return {};
        }
        if (whole.domain_rates.size() > 1 || !whole.coupled_regions.empty())
            return {"Distributed static schedules currently require one rate domain and no coupled numerical regions."};
        std::optional<Rate> declared_rate;
        for (const auto& element : whole.elements) {
            const auto pinned = element->declared_rate();
            const auto* coupled = dynamic_cast<const CoupledIntegration*>(element.get());
            if ((pinned && declared_rate && *pinned != *declared_rate) ||
                dynamic_cast<const RateChangingElement*>(element.get()) || (coupled && coupled->coupled_method() != CoupledMethod::None))
                return {"Distributed static schedules currently require one rate domain and no coupled numerical regions."};
            if (pinned) declared_rate = pinned;
        }

        struct Task {
            std::string node, id;
            int priority{1};
            bool port{};
            std::size_t degree{};
            std::vector<std::size_t> followers;
        };
        std::vector<Task> tasks;
        std::map<std::pair<std::string, std::string>, std::size_t> indices;
        std::map<std::string, detail::CheckedSchema> parts;
        for (const auto& node : placed_nodes(candidate)) {
            const auto part = SchemaLibraryLoader::build_schema(extract_node_schema(candidate, node), registry);
            auto checked = rate ? detail::check_local_schema(part) : detail::check_local_schema_structure(part);
            if (!checked.errors.empty()) return {"Node " + node + ": " + checked.errors.front()};
            for (std::size_t i = 0; i < checked.elements.size(); ++i) {
                const auto& element = checked.elements[i];
                if (element->has_causal_memory()) continue; // published at step entry; committed by NodeRuntime
                const auto& id = checked.flat->elements()[i].id;
                const auto type = element->type_name();
                const auto boundary = boundary_type(type);
                const auto priority = boundary ? (boundary->sink ? 0 : 2) : 1; // send early, receive late
                indices.emplace(std::pair{node, id}, tasks.size());
                tasks.push_back(Task{node, id, priority, dynamic_cast<const detail::SchemaPort*>(element.get()) != nullptr, 0, {}});
            }
            parts.emplace(node, std::move(checked));
        }
        const auto edge = [&](const std::pair<std::string, std::string>& from, const std::pair<std::string, std::string>& to) {
            const auto a = indices.find(from), b = indices.find(to);
            if (a != indices.end() && b != indices.end()) {
                tasks[a->second].followers.push_back(b->second);
                ++tasks[b->second].degree;
            }
        };
        for (const auto& [node, part] : parts)
            for (const auto& c : part.flat->connections()) edge({node, c.from_element}, {node, c.to_element});
        for (const auto& pair : pairs) {
            for (const auto& consumer : pair.consumers) {
                const auto from = std::pair{pair.producer.node_uuid, pair.producer.element};
                const auto to = std::pair{consumer.node_uuid, consumer.element};
                if (!indices.contains(from) || !indices.contains(to)) throw std::invalid_argument("Network boundary missing from causal plan.");
                edge(from, to);
            }
        }
        const auto later = [&tasks](std::size_t a, std::size_t b) {
            return std::tie(tasks[a].priority, tasks[a].node, tasks[a].id) > std::tie(tasks[b].priority, tasks[b].node, tasks[b].id);
        };
        std::priority_queue<std::size_t, std::vector<std::size_t>, decltype(later)> ready(later);
        for (std::size_t i = 0; i < tasks.size(); ++i) if (tasks[i].degree == 0) ready.push(i);
        json::object orders;
        for (const auto& [node, part] : parts) { static_cast<void>(part); orders[node] = json::array{}; }
        std::size_t visited = 0;
        while (!ready.empty()) {
            const auto i = ready.top(); ready.pop(); ++visited;
            const auto& task = tasks[i];
            if (!task.port) orders.at(task.node).as_array().emplace_back(task.id);
            for (const auto child : task.followers) if (--tasks[child].degree == 0) ready.push(child);
        }
        if (visited != tasks.size()) {
            // The tasks left are on, or wait for, a loop through network boundaries without causal memory.
            std::string names;
            std::size_t listed = 0;
            for (const auto& task : tasks) {
                if (task.degree == 0 || task.port) continue;
                if (listed++ < 12) names += (names.empty() ? "" : ", ") + task.id;
            }
            if (listed > 12) names += ", ...";
            return {"A loop through network boundaries is a direct-feedthrough cycle: it needs causal memory (for example "
                    "a Delay) on one of its nodes. Elements on or behind the loop: " + names + "."};
        }
        candidate["causal_schedule"] = json::object{{"version", 1}, {"nodes", std::move(orders)}};
        validate_schedule(candidate);
        diagram = std::move(candidate);
        return {};
    } catch (const std::exception& ex) {
        return {std::string("Cannot plan diagram: ") + ex.what()};
    }
}



auto explicit_boundaries(const json::object& diagram) -> std::vector<BoundaryPair>
{
    struct End {
        std::string id, node;
        BoundaryType type;
        const json::object* params;
        std::string element_type;
    };
    std::map<std::string, std::vector<End>> by_stream;
    for (const auto& value : elements_of(diagram_schema(diagram))) {
        if (!value.is_object()) continue;
        const auto& element = value.as_object();
        const auto* type_name = element.if_contains("type");
        const auto kind = type_name && type_name->is_string() ? boundary_type(type_name->as_string()) : std::nullopt;
        if (!kind) continue;
        const auto id = string_field(element, "id", "element");
        const auto* node = element.if_contains("node");
        if (!node || !node->is_string()) continue; // not placed: a local graph, no deployment
        static const json::object empty;
        const auto* params = element.if_contains("params");
        const auto& p = params && params->is_object() ? params->as_object() : empty;
        const auto* stream_id = p.if_contains("stream_id");
        if (!stream_id || !stream_id->is_string()) {
            throw std::invalid_argument("Network boundary '" + id + "' needs a 'stream_id'.");
        }
        const auto key = wire::to_string(wire::parse_stream_id(std::string(stream_id->as_string())));
        by_stream[key].push_back(End{id, std::string(node->as_string()), *kind, &p, std::string(type_name->as_string())});
    }
    std::vector<BoundaryPair> pairs;
    for (const auto& [key, ends] : by_stream) {
        std::vector<const End*> sinks, sources;
        for (const auto& end : ends) (end.type.sink ? sinks : sources).push_back(&end);
        const auto what = "Stream " + key;
        if (sinks.size() > 1) {
            throw std::invalid_argument(what + " has more than one sink: '" + sinks[0]->id + "' and '" + sinks[1]->id + "'.");
        }
        if (sinks.empty() || sources.empty()) continue; // its partner is outside the diagram: an external stream
        const auto& sink = *sinks.front();
        BoundaryPair pair{wire::parse_stream_id(key), sink.type.kind, {sink.node, sink.id}, {}, std::nullopt};
        std::set<std::string> source_nodes;
        for (const auto* source : sources) {
            if (source->type.kind != sink.type.kind) {
                throw std::invalid_argument(what + ": sink '" + sink.id + "' and source '" + source->id + "' are of different kinds.");
            }
            if (source->node == sink.node) {
                throw std::invalid_argument(what + ": source '" + source->id + "' is on the sink's node; a network boundary connects two nodes.");
            }
            if (!source_nodes.insert(source->node).second) {
                throw std::invalid_argument(what + " has two sources on node " + source->node + ".");
            }
            for (const auto* name : shared_parameters(sink.type.kind)) {
                const auto a = effective_parameter(sink.element_type, *sink.params, name);
                const auto b = effective_parameter(source->element_type, *source->params, name);
                if (!a.is_null() && !b.is_null() && a != b) {
                    throw std::invalid_argument(what + ": '" + sink.id + "' and '" + source->id + "' differ in '" + name + "'.");
                }
            }
            const auto delay = pair.kind == BoundaryKind::Frame && source->params->contains("latency_samples")
                ? index_field(*source->params, "latency_samples", source->id) : 0;
            pair.consumers.push_back({source->node, source->id, delay});
        }
        // producer_node / consumer_nodes are set by deployment (extract_node_schema):
        // whatever the diagram holds there is ignored and overwritten.
        if (sink.type.kind == BoundaryKind::Packet) {
            const auto* roles = sink.params->if_contains("timestamps");
            const auto* rate = sink.params->if_contains("sample_rate");
            pair.per_packet_timestamps = roles && roles->is_array() && !roles->as_array().empty() && (!rate || rate->is_null());
        }
        // The pinned type, from whichever end pins it (they agree where both do).
        std::vector<const End*> all{&sink};
        all.insert(all.end(), sources.begin(), sources.end());
        for (const auto* end : all) {
            const auto* type = end->params->if_contains("type");
            if (!pair.type && type && type->is_string()) pair.type = parse_signal_type(type->as_string());
        }
        pairs.push_back(std::move(pair));
    }
    return pairs;
}

auto producer_endpoints(const json::object& diagram, const std::string_view node_uuid) -> std::vector<transport::DataPeer>
{
    std::unordered_map<std::string, transport::DataPeer> endpoints;
    for (const auto& node : parse_runtime_nodes(diagram)) {
        endpoints[node.node_uuid] = {node.data_endpoint.empty() ? node.endpoint : node.data_endpoint,
                                     node.node_uuid, node.data_security == "trusted_plaintext"};
    }
    std::vector<transport::DataPeer> result;
    for (const auto& pair : explicit_boundaries(diagram)) {
        const bool consumes = std::ranges::any_of(pair.consumers, [&](const auto& c) { return c.node_uuid == node_uuid; });
        if (!consumes) continue;
        const auto it = endpoints.find(pair.producer.node_uuid);
        if (it == endpoints.end() || it->second.url.empty()) {
            throw std::invalid_argument("Stream " + wire::to_string(pair.stream_id) + ": producer node " + pair.producer.node_uuid +
                                        " (sink '" + pair.producer.element + "') has no endpoint in 'runtime_nodes'.");
        }
        if (std::ranges::find(result, it->second) == result.end()) result.push_back(it->second);
    }
    return result;
}

} // namespace s7::deployment
