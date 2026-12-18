// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Splitting one diagram across nodes: placement, explicit network boundaries
// and the part each node runs.
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <set>
#include <vector>

#include "s7/deployment_client.hpp"
#include "s7/diagram_deployment.hpp"
#include "s7/net.hpp"
#include "s7/schema_library.hpp"

#include <functional>

namespace {

namespace json = boost::json;
namespace deployment = s7::deployment;
using s7::SignalType;

void expect(const bool condition, const std::string& what)
{
    if (!condition) {
        throw std::runtime_error("Check failed: " + what);
    }
}

constexpr const char* kA = "aaaaaaaa-0000-4000-8000-000000000001";
constexpr const char* kB = "bbbbbbbb-0000-4000-8000-000000000002";
constexpr const char* kC = "cccccccc-0000-4000-8000-000000000003";

constexpr const char* kStream = "5e4d3c2b-1a09-4f8e-8d7c-6b5a49382716";

// x (I16 constant, node A) feeds a Gain on A and, through the explicit
// boundary x_out ... x_b / x_c, a Gain on B and C; B's gain feeds another Gain
// on B. Nothing is wired across nodes.
json::object make_diagram()
{
    return json::parse(R"json({
        "document_kind": "s7.diagram",
        "runtime_nodes": [
            { "node_uuid": "aaaaaaaa-0000-4000-8000-000000000001", "name": "a", "endpoint": "ws://127.0.0.1:9101" },
            { "node_uuid": "bbbbbbbb-0000-4000-8000-000000000002", "name": "b", "endpoint": "ws://127.0.0.1:9102" },
            { "node_uuid": "cccccccc-0000-4000-8000-000000000003", "name": "c", "endpoint": "ws://127.0.0.1:9103" }
        ],
        "schema": {
            "name": "split",
            "elements": [
                { "id": "x", "type": "Constant", "params": { "type": "I16", "value": -1234 }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
                { "id": "local", "type": "Gain", "params": { "factor": 1 }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
                { "id": "x_out", "type": "NetSink", "params": { "type": "I16", "stream_id": "5e4d3c2b-1a09-4f8e-8d7c-6b5a49382716" }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
                { "id": "x_b", "type": "NetSource", "params": { "type": "I16", "stream_id": "5e4d3c2b-1a09-4f8e-8d7c-6b5a49382716" }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
                { "id": "g", "type": "Gain", "params": { "factor": 2 }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
                { "id": "out", "type": "Gain", "params": { "factor": 1 }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
                { "id": "x_c", "type": "NetSource", "params": { "type": "I16", "stream_id": "5e4d3c2b-1a09-4f8e-8d7c-6b5a49382716" }, "node": "cccccccc-0000-4000-8000-000000000003" },
                { "id": "h", "type": "Gain", "params": { "factor": 3 }, "node": "cccccccc-0000-4000-8000-000000000003" }
            ],
            "connections": [
                { "from_element": "x", "from_port": 0, "to_element": "local", "to_port": 0 },
                { "from_element": "x", "from_port": 0, "to_element": "x_out", "to_port": 0 },
                { "from_element": "x_b", "from_port": 0, "to_element": "g", "to_port": 0 },
                { "from_element": "g", "from_port": 0, "to_element": "out", "to_port": 0 },
                { "from_element": "x_c", "from_port": 0, "to_element": "h", "to_port": 0 }
            ]
        },
        "diagram": { "version": 1, "nodes": [], "wires": [] }
    })json").as_object();
}

s7::Schema build(const json::object& schema_json)
{
    auto schema = s7::SchemaLibraryLoader::build_schema(schema_json);
    if (!schema.rate()) schema.set_rate(s7::Rate::from_hz(1));
    return schema;
}

bool has_element(const json::object& schema, const std::string& id)
{
    for (const auto& element : schema.at("elements").as_array()) {
        if (element.as_object().at("id").as_string() == id) {
            return true;
        }
    }
    return false;
}

json::object& element_params(json::object& diagram, std::string_view id)
{
    for (auto& element : diagram.at("schema").as_object().at("elements").as_array()) {
        if (element.as_object().at("id").as_string() == id) {
            return element.as_object()["params"].as_object();
        }
    }
    throw std::runtime_error("no element " + std::string(id));
}

json::object params_of(const json::object& schema, const std::string& id)
{
    for (const auto& element : schema.at("elements").as_array()) {
        if (element.as_object().at("id").as_string() == id) {
            return element.as_object().at("params").as_object();
        }
    }
    return {};
}

bool reports(const std::vector<std::string>& errors, const std::string& text)
{
    return std::ranges::any_of(errors, [&](const std::string& e) { return e.find(text) != std::string::npos; });
}

std::string joined(const std::vector<std::string>& errors)
{
    std::string text;
    for (const auto& e : errors) text += e + "\n";
    return text;
}

// Deployment checks the diagram and never inserts network communication.
void test_placement_and_refusals()
{
    auto diagram = make_diagram();
    expect(deployment::placed_nodes(diagram) == std::vector<std::string>{kA, kB, kC}, "placed nodes in order");
    expect(deployment::check_network_boundaries(diagram).empty(), "explicit boundaries pass: " + joined(deployment::check_network_boundaries(diagram)));

    // A wire between nodes is refused, naming it, with the hint to place a boundary.
    auto wired = diagram;
    auto& connections = wired.at("schema").as_object().at("connections").as_array();
    connections.push_back(json::parse(R"({ "from_element": "x", "from_port": 0, "to_element": "h", "to_port": 0 })"));
    const auto crossing = deployment::check_network_boundaries(wired);
    expect(crossing.size() == 1 && reports(crossing, "x:0 -> h:0") && reports(crossing, "crosses nodes") &&
               reports(crossing, "NetSink"),
           "a wire between nodes is refused: " + joined(crossing));
    bool rejected = false;
    try {
        static_cast<void>(deployment::extract_node_schema(wired, kC));
    } catch (const std::invalid_argument& ex) {
        rejected = std::string(ex.what()).find("crosses nodes") != std::string::npos;
    }
    expect(rejected, "a node part refuses a connection between nodes");

    // A generated 'streams' list from older versions is refused; an empty one is harmless.
    auto old = diagram;
    old["streams"] = json::array{json::object{{"stream_id", kStream}}};
    expect(reports(deployment::check_network_boundaries(old), "tools/update_diagrams.py"), "a streams list is refused");
    rejected = false;
    try {
        static_cast<void>(deployment::extract_node_schema(old, kA));
    } catch (const std::invalid_argument& ex) {
        rejected = std::string(ex.what()).find("'streams' list") != std::string::npos;
    }
    expect(rejected, "a node part refuses a streams list");
    old["streams"] = json::array{};
    expect(deployment::check_network_boundaries(old).empty(), "an empty streams list is accepted");

    // Placement problems are reported and leave the diagram unchanged.
    auto& elements = diagram["schema"].as_object()["elements"].as_array();
    elements[1].as_object().erase("node");
    elements[5].as_object()["node"] = "dddddddd-0000-4000-8000-000000000004";
    const auto before = json::serialize(diagram);
    const auto errors = deployment::check_network_boundaries(diagram);
    expect(reports(errors, "'local' is not placed") && reports(errors, "'out' is placed on node dddddddd"),
           "unplaced element and unknown node reported: " + joined(errors));
    expect(reports(errors, "g:0 -> out:0"), "and the wire to the moved element crosses nodes");
    expect(json::serialize(diagram) == before, "diagram unchanged");

    // dt must be positive.
    auto bad_dt = make_diagram();
    bad_dt["dt"] = 0;
    expect(!deployment::check_network_boundaries(bad_dt).empty(), "dt must be positive");
}

void test_node_parts()
{
    auto diagram = make_diagram();
    const auto a = deployment::extract_node_schema(diagram, kA);
    expect(a.at("elements").as_array().size() == 3 && has_element(a, "x") && has_element(a, "local") && has_element(a, "x_out"),
           "A runs x, local and its NetSink, nothing added: " + json::serialize(a));
    expect(!a.at("elements").as_array()[0].as_object().contains("node"), "placement is not part of the runtime schema");
    const auto b = deployment::extract_node_schema(diagram, kB);
    expect(b.at("elements").as_array().size() == 3 && has_element(b, "x_b") && has_element(b, "g") && has_element(b, "out"),
           "B runs its NetSource, g and out: " + json::serialize(b));
    expect(params_of(a, "x_out").at("consumer_nodes") == json::array{kB, kC}, "the NetSink serves only the consumer nodes");
    expect(params_of(b, "x_b").at("producer_node") == kA, "the NetSource accepts only the producer node");

    // Both ends must agree on the packet size: a consumer with a smaller limit
    // would reject the producer's packets as malformed.
    auto large = diagram;
    element_params(large, "x_out")["max_elements_per_packet"] = 4800;
    expect(reports(deployment::check_network_boundaries(large), "differ in 'max_elements_per_packet'"), "packet sizes must agree");
    element_params(large, "x_b")["max_elements_per_packet"] = 4800;
    element_params(large, "x_c")["max_elements_per_packet"] = 4800;
    expect(deployment::check_network_boundaries(large).empty(), "agreeing packet sizes pass");

    expect(deployment::producer_endpoints(diagram, kB) == std::vector<s7::transport::DataPeer>{{"ws://127.0.0.1:9101", kA}},
           "B connects to A and expects A's identity");
    expect(deployment::producer_endpoints(diagram, kA).empty(), "A consumes nothing");

    auto split = diagram;
    auto& producer_node = split["runtime_nodes"].as_array()[0].as_object();
    producer_node["endpoint"] = "wss://127.0.0.1:9101";
    producer_node["data_endpoint"] = "ws://127.0.0.1:9201";
    producer_node["data_security"] = "trusted_plaintext";
    expect(deployment::producer_endpoints(split, kB) == std::vector<s7::transport::DataPeer>{{"ws://127.0.0.1:9201", kA, true}},
           "data routing selects the separate plaintext endpoint and explicit policy");
    for (const auto* bad : {"mtls", "unknown"}) {
        producer_node["data_security"] = bad;
        bool rejected = false;
        try { static_cast<void>(deployment::producer_endpoints(split, kB)); }
        catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected, "invalid data policy or scheme is refused");
    }
    producer_node["data_security"] = "mtls";
    producer_node["data_endpoint"] = "wss://127.0.0.1:9201";
    expect(deployment::producer_endpoints(split, kB) == std::vector<s7::transport::DataPeer>{{"wss://127.0.0.1:9201", kA}},
           "separate encrypted data endpoint preserves certificate identity checks");

    // Run A and B in one process: B's graph computes from A's values.
    auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
    s7::RuntimeNetContext::set_endpoint(endpoint);
    {
        s7::NodeRuntime node_a{s7::Compiler::compile(build(a))};
        s7::NodeRuntime node_b{s7::Compiler::compile(build(b))};
        for (int step = 0; step < 3; ++step) {
            node_a.step();
            node_b.step();
            expect(node_b.output_of<SignalType::I16>("out") == -2468, "B computes from A's stream");
        }
        expect(node_b.output_type_of("x_b") == SignalType::I16, "NetSource pinned to the stream type");
    }
    s7::RuntimeNetContext::set_endpoint(nullptr);
}


// The explicit editing action (Studio, s7ctl insert-boundaries) turns wires
// between nodes into boundary pairs; deployment then accepts the diagram.
void test_insert_boundaries()
{
    auto wired = json::parse(R"json({
        "document_kind": "s7.diagram", "dt": 0.001,
        "runtime_nodes": [
            { "node_uuid": "aaaaaaaa-0000-4000-8000-000000000001", "name": "a", "endpoint": "ws://127.0.0.1:9101" },
            { "node_uuid": "bbbbbbbb-0000-4000-8000-000000000002", "name": "b", "endpoint": "ws://127.0.0.1:9102" },
            { "node_uuid": "cccccccc-0000-4000-8000-000000000003", "name": "c", "endpoint": "ws://127.0.0.1:9103" }
        ],
        "schema": { "name": "wired", "elements": [
            { "id": "x", "type": "Constant", "params": { "type": "I16", "value": 7 }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
            { "id": "local", "type": "Gain", "params": { "factor": 1 }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
            { "id": "g", "type": "Gain", "params": { "factor": 2 }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
            { "id": "g2", "type": "Gain", "params": { "factor": 3 }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
            { "id": "h", "type": "Gain", "params": { "factor": 3 }, "node": "cccccccc-0000-4000-8000-000000000003" }
        ], "connections": [
            { "from_element": "x", "from_port": 0, "to_element": "local", "to_port": 0 },
            { "from_element": "x", "from_port": 0, "to_element": "g", "to_port": 0 },
            { "from_element": "x", "from_port": 0, "to_element": "g2", "to_port": 0 },
            { "from_element": "x", "from_port": 0, "to_element": "h", "to_port": 0 }
        ] }
    })json").as_object();
    expect(!deployment::check_network_boundaries(wired).empty(), "the wired diagram is refused");

    // Only the selected wire.
    auto one = wired;
    auto only_h = deployment::insert_network_boundaries(one, [](const auto&, auto, const std::string& to, auto) { return to == "h"; });
    expect(only_h.errors.empty() && only_h.inserted == std::vector<std::string>{"x_send", "x_receive_3"}, "one wire, one pair");
    expect(deployment::check_network_boundaries(one).size() == 2, "the other wires still cross nodes");
    element_params(one, "x_send")["max_elements_per_packet"] = 128;
    element_params(one, "x_receive_3")["max_elements_per_packet"] = 128;
    const auto extended = deployment::insert_network_boundaries(one);
    expect(extended.errors.empty() && extended.inserted == std::vector<std::string>{"x_receive_2"} &&
               extended.added_connections.size() == 2, "both B wires reuse the existing stream through one new source");
    expect(element_params(one, "x_receive_2").at("max_elements_per_packet") == 128 &&
               deployment::check_network_boundaries(one).empty(), "the new source inherits the custom stream configuration");

    // Alternate UUID spellings name the same endpoint on node C.
    element_params(one, "x_send")["stream_id"] = kStream;
    element_params(one, "x_receive_2")["stream_id"] = kStream;
    element_params(one, "x_receive_3")["stream_id"] = "5E4D3C2B-1A09-4F8E-8D7C-6B5A49382716";
    auto& schema = one.at("schema").as_object();
    schema.at("elements").as_array().push_back(json::object{{"id", "h2"}, {"type", "Gain"}, {"node", kC}});
    schema.at("connections").as_array().push_back(json::object{
        {"from_element", "x"}, {"from_port", 0}, {"to_element", "h2"}, {"to_port", 0}});
    const auto same_stream = deployment::insert_network_boundaries(one);
    expect(same_stream.errors.empty() && same_stream.inserted.empty() && same_stream.added_connections.size() == 1 &&
               same_stream.added_connections.front().from_element == "x_receive_3" &&
               deployment::check_network_boundaries(one).empty(), "an existing source is reused by UUID identity");

    auto inserted = deployment::insert_network_boundaries(wired);
    expect(inserted.errors.empty(), "inserted: " + joined(inserted.errors));
    expect(inserted.inserted == std::vector<std::string>{"x_send", "x_receive_2", "x_receive_3"},
           "one sink per producing port, one source per consuming node");
    expect(deployment::check_network_boundaries(wired).empty(), "accepted after the insertion: " + joined(deployment::check_network_boundaries(wired)));
    const auto& sink = element_params(wired, "x_send");
    expect(sink.at("type") == "I16" && sink.at("sample_rate") == json::array{1000, 1} && sink.at("timestamps") == json::array{"MODEL_TIME"},
           "typed and sampled at 1 / dt: " + json::serialize(sink));
    const auto b = deployment::extract_node_schema(wired, kB);
    expect(b.at("connections").as_array().size() == 2, "B's source feeds both of its consumers once");
    const auto again = deployment::insert_network_boundaries(wired);
    expect(again.errors.empty() && again.inserted.empty(), "nothing left to insert");

    // A 'streams' list from an earlier version is consumed; its id and settings are kept.
    auto old = make_diagram();
    auto& connections = old.at("schema").as_object().at("connections").as_array();
    auto& elements = old.at("schema").as_object().at("elements").as_array();
    elements.erase(std::remove_if(elements.begin(), elements.end(), [](const json::value& e) {
        return std::string(e.as_object().at("type").as_string()).starts_with("Net"); }), elements.end());
    connections = json::array{json::parse(R"({ "from_element": "x", "from_port": 0, "to_element": "local", "to_port": 0 })"),
                              json::parse(R"({ "from_element": "x", "from_port": 0, "to_element": "g", "to_port": 0 })"),
                              json::parse(R"({ "from_element": "g", "from_port": 0, "to_element": "out", "to_port": 0 })")};
    old["streams"] = json::array{json::parse(R"({ "stream_id": "5e4d3c2b-1a09-4f8e-8d7c-6b5a49382716", "data_type": "I16",
        "producer": { "node_uuid": "aaaaaaaa-0000-4000-8000-000000000001", "element": "x", "port": 0 },
        "consumers": [ { "node_uuid": "bbbbbbbb-0000-4000-8000-000000000002", "element": "g", "port": 0 } ],
        "max_elements_per_packet": 480, "timestamps": [ { "role": "PROCESSING_TIME", "clock_domain": "utc" } ] })")};
    const auto migrated = deployment::insert_network_boundaries(old);
    expect(migrated.errors.empty() && !old.contains("streams"), "the streams list is consumed");
    expect(element_params(old, "x_send").at("stream_id") == kStream && element_params(old, "x_receive_2").at("max_elements_per_packet") == 480,
           "the saved stream keeps its id and settings");
    expect(deployment::check_network_boundaries(old).empty(), "the migrated diagram is accepted");
}

void test_insert_array_boundaries()
{
    auto diagram = make_diagram();
    diagram["dt"] = 0.001;
    diagram["schema"] = json::parse(R"({
        "name":"array-wire",
        "elements":[
            {"id":"left","type":"Constant","params":{"value":1.0,"type":"F64"},"node":"aaaaaaaa-0000-4000-8000-000000000001"},
            {"id":"right","type":"Constant","params":{"value":2.0,"type":"F64"},"node":"aaaaaaaa-0000-4000-8000-000000000001"},
            {"id":"pack","type":"PackVector","params":{"components":2,"type":"F64"},"node":"aaaaaaaa-0000-4000-8000-000000000001"},
            {"id":"unpack","type":"UnpackVector","params":{"components":2,"type":"F64"},"node":"bbbbbbbb-0000-4000-8000-000000000002"}
        ],
        "connections":[
            {"from_element":"left","from_port":0,"to_element":"pack","to_port":0},
            {"from_element":"right","from_port":0,"to_element":"pack","to_port":1},
            {"from_element":"pack","from_port":0,"to_element":"unpack","to_port":0}
        ]
    })");
    const auto plan = deployment::insert_network_boundaries(diagram);
    expect(plan.errors.empty() && plan.inserted == std::vector<std::string>{"pack_send", "pack_receive_2"},
           "inserted both array endpoints: " + joined(plan.errors));
    for (const auto& id : plan.inserted) {
        const auto& params = element_params(diagram, id);
        expect(params.at("type") == "F64" && params.at("shape") == json::array{2} &&
               params.at("sample_rate") == json::array{1000, 1}, "each array endpoint keeps the resolved shape and rate");
    }
    const auto errors = deployment::plan_causal_schedule(diagram);
    expect(errors.empty() && deployment::explicit_boundaries(diagram).front().kind == deployment::BoundaryKind::Array,
           "the converted array graph validates and schedules: " + joined(errors));
}

// Stream timing is the boundary elements' own parameters (sample_rate,
// timestamps); the diagram's dt is the model-time base.
void test_timing()
{
    auto diagram = make_diagram();
    for (const auto* id : {"x_out", "x_b", "x_c"}) {
        element_params(diagram, id)["timestamps"] = json::array{"PROCESSING_TIME"};
    }
    expect(deployment::check_network_boundaries(diagram).empty(), "processing-time stamps on both ends");
    const auto pairs = deployment::explicit_boundaries(diagram);
    expect(pairs.size() == 1 && pairs[0].per_packet_timestamps, "stamps without a sample rate travel per packet");

    // The producer stamps each element; the consumer receives the stamp.
    const auto a = deployment::extract_node_schema(diagram, kA);
    auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
    s7::RuntimeNetContext::set_endpoint(endpoint);
    {
        s7::NodeRuntime node_a{s7::Compiler::compile(build(a))};
        node_a.step();
        auto consumer_config = s7::net_stream_config(kStream);
        consumer_config.type = SignalType::I16;
        consumer_config.timestamp_roles = {s7::wire::TimestampRole::ProcessingTime};
        const auto consumer = endpoint->open_consumer(consumer_config);
        std::int16_t value = 0;
        const auto result = endpoint->receive(consumer, &value, 1);
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        expect(result.fault == s7::stream::FaultCode::None && value == -1234, "value received");
        expect(result.timestamps.size() == 1 && result.timestamps[0].role == s7::wire::TimestampRole::ProcessingTime &&
                   now - result.timestamps[0].nanoseconds >= 0 && now - result.timestamps[0].nanoseconds < 10'000'000'000,
               "stamped with the producer's UTC clock");
    }
    s7::RuntimeNetContext::set_endpoint(nullptr);

    // A uniformly sampled stream: the ends must agree on the rate.
    auto sampled = make_diagram();
    for (const auto* id : {"x_out", "x_b", "x_c"}) {
        element_params(sampled, id)["sample_rate"] = json::array{2000, 1};
        element_params(sampled, id)["timestamps"] = json::array{"MODEL_TIME"};
    }
    expect(deployment::check_network_boundaries(sampled).empty(), "a sampled stream with agreeing rates");
    expect(!deployment::explicit_boundaries(sampled)[0].per_packet_timestamps, "model time follows from the sample rate");
    element_params(sampled, "x_c")["sample_rate"] = json::array{1000, 1};
    expect(reports(deployment::check_network_boundaries(sampled), "differ in 'sample_rate'"), "rates must agree");

    // The model-time base.
    diagram["dt"] = 0.0005;
    expect(deployment::model_time_step_ns(diagram) == 500'000, "dt in ns");
    diagram["dt"] = 1.0 / 3.0;
    expect(deployment::model_time_rate(diagram) == s7::Rate{3, 1}, "the model-time rate is exactly 1 / dt");
    diagram["dt"] = 1.0 / 44100;
    expect(deployment::model_time_rate(diagram) == s7::Rate{44100, 1}, "44.1 kHz is exact, not 1e9 / 22676 ns");
    expect(deployment::model_time_step_ns(diagram) == 22676, "the ns step only paces real time");
    diagram.at("schema").as_object()["dt"] = 0.0005;
    expect(s7::SchemaLibraryLoader::build_schema(deployment::extract_node_schema(diagram, kA)).rate() == s7::Rate{44100, 1},
           "a standalone node fragment inherits the diagram's exact model-time seed");
    diagram["dt"] = nullptr;
    expect(!deployment::model_time_rate(diagram) && !deployment::model_time_step_ns(diagram),
           "an embedded schema seed alone does not schedule a deployment on a UTC grid");
    expect(s7::SchemaLibraryLoader::build_schema(deployment::extract_node_schema(diagram, kA)).rate() == s7::Rate{2000, 1},
           "the node fragment keeps the inner schema's seed without a diagram-level step");

    // A NetSink cannot stamp model time by itself.
    bool rejected = false;
    try {
        auto schema = build(json::parse(R"json({ "name": "bad", "elements": [
            { "id": "c", "type": "Constant", "params": { "value": 1 } },
            { "id": "s", "type": "NetSink", "params": { "stream_id": "1e2d3c4b-5a69-4788-9a0b-1c2d3e4f5a6b", "timestamps": ["MODEL_TIME"] } } ],
            "connections": [ { "from_element": "c", "from_port": 0, "to_element": "s", "to_port": 0 } ] })json").as_object());
        static_cast<void>(s7::Compiler::compile(schema));
    } catch (const std::exception& ex) {
        rejected = std::string(ex.what()).find("MODEL_TIME") != std::string::npos;
    }
    expect(rejected, "MODEL_TIME without a sample rate is refused");
}


// The stream descriptor fixtures shared by every implementation
// (tools/gen_wire_fixtures.py): valid descriptors read to their canonical
// form, invalid ones refused.
void test_descriptor_fixtures()
{
    std::ifstream in(S7_WIRE_FIXTURES);
    expect(static_cast<bool>(in), "fixture file readable");
    const auto fixtures = json::parse(std::string(std::istreambuf_iterator<char>(in), {})).as_object();
    std::size_t checked = 0;
    for (const auto& entry : fixtures.at("descriptors").as_array()) {
        const auto& fixture = entry.as_object();
        const auto name = std::string(fixture.at("name").as_string());
        const json::object diagram{{"streams", json::array{fixture.at("descriptor")}}};
        const auto streams = deployment::parse_streams(diagram);
        expect(streams.size() == 1, name + ": one stream");
        expect(json::value(deployment::to_json(streams.front())) == fixture.at("canonical"),
               name + ": canonical form " + json::serialize(deployment::to_json(streams.front())));
        ++checked;
    }
    for (const auto& entry : fixtures.at("invalid_descriptors").as_array()) {
        const auto& fixture = entry.as_object();
        const auto name = std::string(fixture.at("name").as_string());
        bool refused = false;
        try {
            static_cast<void>(deployment::parse_streams(json::object{{"streams", json::array{fixture.at("descriptor")}}}));
        } catch (const std::exception&) {
            refused = true;
        }
        expect(refused, name + " is refused (" + std::string(fixture.at("reason").as_string()) + ")");
        ++checked;
    }
    expect(checked >= 20, "descriptor fixtures checked");
}


// Nested schemas are placed and deployed whole: each node flattens its own
// part when it compiles it (ADR-024), so a boundary may be fed by a nested
// schema's exposed output and feed another's exposed input, and inside a node
// a loop may close through a nested schema's internal memory.
void test_nested_boundaries()
{
    auto diagram = json::parse(R"json({
        "document_kind": "s7.diagram",
        "runtime_nodes": [
            { "node_uuid": "aaaaaaaa-0000-4000-8000-000000000001", "name": "a", "endpoint": "ws://127.0.0.1:9101" },
            { "node_uuid": "bbbbbbbb-0000-4000-8000-000000000002", "name": "b", "endpoint": "ws://127.0.0.1:9102" }
        ],
        "schema": {
            "name": "nested_split", "dt": 1.0,
            "elements": [
                { "id": "src", "type": "Constant", "params": { "value": 1.5 }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
                { "id": "box_a", "type": "Schema", "node": "aaaaaaaa-0000-4000-8000-000000000001", "schema": {
                    "name": "box_a", "dt": 1.0,
                    "elements": [ { "id": "double", "type": "Gain", "params": { "factor": 2 } } ],
                    "connections": [],
                    "exposed_inputs": [ { "name": "u", "type": "F64", "element": "double", "port": 0 } ],
                    "exposed_outputs": [ { "name": "y", "type": "F64", "element": "double", "port": 0 } ] } },
                { "id": "send", "type": "NetSink", "params": { "type": "F64", "stream_id": "7d6c5b4a-3928-4e7f-9a1b-2c3d4e5f6a7b" }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
                { "id": "receive", "type": "NetSource", "params": { "type": "F64", "stream_id": "7d6c5b4a-3928-4e7f-9a1b-2c3d4e5f6a7b" }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
                { "id": "sum", "type": "Adder", "params": {}, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
                { "id": "box_b", "type": "Schema", "node": "bbbbbbbb-0000-4000-8000-000000000002", "schema": {
                    "name": "box_b", "dt": 1.0,
                    "elements": [ { "id": "delay", "type": "Delay", "params": {} } ],
                    "connections": [],
                    "exposed_inputs": [ { "name": "u", "type": "F64", "element": "delay", "port": 0 } ],
                    "exposed_outputs": [ { "name": "y", "type": "F64", "element": "delay", "port": 0 } ] } }
            ],
            "connections": [
                { "from_element": "src", "from_port": 0, "to_element": "box_a", "to_port": 0 },
                { "from_element": "box_a", "from_port": 0, "to_element": "send", "to_port": 0 },
                { "from_element": "receive", "from_port": 0, "to_element": "sum", "to_port": 0 },
                { "from_element": "sum", "from_port": 0, "to_element": "box_b", "to_port": 0 },
                { "from_element": "box_b", "from_port": 0, "to_element": "sum", "to_port": 1 }
            ]
        },
        "diagram": { "version": 1, "nodes": [], "wires": [] }
    })json").as_object();
    expect(deployment::check_network_boundaries(diagram).empty(), "explicit boundary around nested schemas");
    const auto a = deployment::extract_node_schema(diagram, kA);
    const auto b = deployment::extract_node_schema(diagram, kB);
    expect(has_element(a, "box_a") && has_element(b, "box_b"), "each node gets its nested schema whole");

    auto endpoint = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
    s7::RuntimeNetContext::set_endpoint(endpoint);
    {
        auto with_dt = [](json::object part) {
            part["dt"] = 1.0;
            return s7::SchemaLibraryLoader::build_schema(json::value(std::move(part)), s7::ElementRegistry::instance());
        };
        s7::NodeRuntime node_a{s7::Compiler::compile(with_dt(a))};
        s7::NodeRuntime node_b{s7::Compiler::compile(with_dt(b))};
        // On B, sum[n] = 3 + sum[n-1] through box_b's internal Delay.
        std::vector<double> sums;
        for (int step = 0; step < 3; ++step) {
            node_a.step();
            node_b.step();
            sums.push_back(node_b.real_output_of("sum"));
        }
        expect(node_a.real_output_of("box_a") == 3.0, "A's nested output feeds the stream");
        expect(sums == std::vector<double>{3, 6, 9}, "B's loop through the nested Delay");
        expect(node_b.real_output_of("box_b/delay") == 6.0, "B's nested element addressed by path");
    }
    s7::RuntimeNetContext::set_endpoint(nullptr);
}

} // namespace

// Explicit network boundaries (S7_Architecture_Overview.md): sink/source
// elements placed in the diagram are paired by stream_id, checked, given
// their data connection and schedule edges, and never generated.
void test_explicit_boundaries()
{
    const auto sid = "6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d";
    auto diagram = json::parse(R"json({
        "document_kind": "s7.diagram",
        "dt": 0.01,
        "runtime_nodes": [
            { "node_uuid": "aaaaaaaa-0000-4000-8000-000000000001", "name": "a", "endpoint": "ws://127.0.0.1:9101" },
            { "node_uuid": "bbbbbbbb-0000-4000-8000-000000000002", "name": "b", "endpoint": "ws://127.0.0.1:9102" },
            { "node_uuid": "cccccccc-0000-4000-8000-000000000003", "name": "c", "endpoint": "ws://127.0.0.1:9103" }
        ],
        "schema": { "name": "explicit", "elements": [
            { "id": "x", "type": "Constant", "params": { "value": 1 }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
            { "id": "send", "type": "NetSink", "params": { "type": "F64", "stream_id": "6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d" }, "node": "aaaaaaaa-0000-4000-8000-000000000001" },
            { "id": "rb", "type": "NetSource", "params": { "type": "F64", "stream_id": "6A5B4C3D-2E1F-4A0B-9C8D-7E6F5A4B3C2D" }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
            { "id": "gb", "type": "Gain", "params": { "factor": 2 }, "node": "bbbbbbbb-0000-4000-8000-000000000002" },
            { "id": "rc", "type": "NetSource", "params": { "type": "F64", "stream_id": "6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d", "producer_node": "aaaaaaaa-0000-4000-8000-000000000001" }, "node": "cccccccc-0000-4000-8000-000000000003" },
            { "id": "external", "type": "NetSource", "params": { "type": "F64", "stream_id": "11111111-0000-4000-8000-0000000000ee" }, "node": "cccccccc-0000-4000-8000-000000000003" }
        ], "connections": [
            { "from_element": "x", "from_port": 0, "to_element": "send", "to_port": 0 },
            { "from_element": "rb", "from_port": 0, "to_element": "gb", "to_port": 0 }
        ] }
    })json").as_object();

    const auto pairs = deployment::explicit_boundaries(diagram);
    expect(pairs.size() == 1 && s7::wire::to_string(pairs[0].stream_id) == sid && pairs[0].kind == deployment::BoundaryKind::Packet &&
               pairs[0].producer.element == "send" && pairs[0].consumers.size() == 2 && pairs[0].type == SignalType::F64,
           "one fan-out pair (any UUID spelling); the unpaired source is an external stream");

    // Checked, and nothing is generated.
    expect(deployment::check_network_boundaries(diagram).empty(), "explicit boundaries accepted");
    expect(!diagram.contains("streams"), "nothing generated");

    // Each consumer node connects to the sink's node; the bindings are completed where unset.
    const auto peers = deployment::producer_endpoints(diagram, kB);
    expect(peers.size() == 1 && peers[0].node_uuid == kA && peers[0].url == "ws://127.0.0.1:9101", "B connects to A");
    expect(deployment::producer_endpoints(diagram, kA).empty(), "A produces only");
    const auto find = [](const json::object& part, const char* id) -> const json::object& {
        for (const auto& element : part.at("elements").as_array())
            if (element.as_object().at("id").as_string() == id) return element.as_object();
        throw std::runtime_error(std::string("no element ") + id);
    };
    const auto part_a = deployment::extract_node_schema(diagram, kA);
    const auto& sink_nodes = find(part_a, "send").at("params").as_object().at("consumer_nodes").as_array();
    expect(sink_nodes.size() == 2, "the sink's consumer_nodes completed from the pairing");
    const auto part_b = deployment::extract_node_schema(diagram, kB);
    expect(find(part_b, "rb").at("params").as_object().at("producer_node").as_string() == kA, "the source's producer_node completed");
    expect(part_b.at("elements").as_array().size() == 2, "no stream end was added to B's part");

    // The schedule orders the sink before each source.
    expect(deployment::plan_causal_schedule(diagram).empty(), "planned");
    const auto& nodes = diagram.at("causal_schedule").as_object().at("nodes").as_object();
    expect(nodes.at(kB).as_array().front().as_string() == "rb", "B starts with its receive");

    // Inconsistent pairings are refused, naming the elements.
    const auto refused = [&](const std::function<void(json::array&)>& change, const std::string& message) {
        auto broken = diagram;
        broken.erase("causal_schedule");
        change(broken.at("schema").as_object().at("elements").as_array());
        const auto errors = deployment::check_network_boundaries(broken);
        expect(reports(errors, message), "refused with '" + message + "': " + (errors.empty() ? std::string("accepted") : joined(errors)));
    };
    const auto params = [](json::array& elements, const char* id) -> json::object& {
        for (auto& element : elements)
            if (element.as_object().at("id").as_string() == id) return element.as_object().at("params").as_object();
        throw std::runtime_error(std::string("no element ") + id);
    };
    refused([&](json::array& el) { params(el, "rb")["type"] = "F32"; }, "differ in 'type'");
    // producer_node / consumer_nodes are set by deployment: values in the diagram are overwritten.
    {
        auto overwritten = diagram;
        auto& elements = overwritten.at("schema").as_object().at("elements").as_array();
        params(elements, "rc")["producer_node"] = kB;
        params(elements, "send")["consumer_nodes"] = json::array{std::string(s7::kUndeployedNode)};
        expect(deployment::explicit_boundaries(overwritten).size() == 1, "wrong bindings do not refuse the pairing");
        const auto part_c = deployment::extract_node_schema(overwritten, kC);
        expect(find(part_c, "rc").at("params").as_object().at("producer_node").as_string() == kA, "producer_node overwritten");
        const auto sent = deployment::extract_node_schema(overwritten, kA);
        const auto& nodes_now = find(sent, "send").at("params").as_object().at("consumer_nodes").as_array();
        expect(nodes_now.size() == 2 && nodes_now[0].as_string() != s7::kUndeployedNode, "consumer_nodes overwritten");
    }
    refused([&](json::array& el) { el.push_back(json::parse(R"({"id":"send2","type":"NetSink","params":{"type":"F64","stream_id":"6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d"},"node":"bbbbbbbb-0000-4000-8000-000000000002"})")); },
            "more than one sink");
    refused([&](json::array& el) { el.push_back(json::parse(R"({"id":"rb2","type":"NetSource","params":{"type":"F64","stream_id":"6a5b4c3d-2e1f-4a0b-9c8d-7e6f5a4b3c2d"},"node":"bbbbbbbb-0000-4000-8000-000000000002"})")); },
            "two sources on node");
    refused([&](json::array& el) { el[2].as_object()["node"] = kA; }, "on the sink's node");
}

int main()
try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    s7::register_net_elements(s7::ElementRegistry::instance());
    test_placement_and_refusals();
    test_node_parts();
    test_insert_boundaries();
    test_insert_array_boundaries();
    test_timing();
    test_descriptor_fixtures();
    test_nested_boundaries();
    test_explicit_boundaries();
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "s7net diagram deployment smoke: " << ex.what() << '\n';
    return 1;
}
