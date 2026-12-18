// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Studio's embedded node (ADR-030), as a node like any other: a headless
// producer node (a separate process, as in a real deployment) is deployed
// with a diagram whose receiving part is placed on the embedded node; the
// embedded node, controlled by direct C++ calls, runs
// that part and receives the producer's stream over mTLS. A NetSink on the
// embedded node, which serves no data, discards its input.
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <boost/json.hpp>

#include <s7/builtin_element_registry.hpp>
#include <s7/deployment_client.hpp>
#include <s7/diagram_deployment.hpp>
#include <s7/net.hpp>
#include <s7/runtime_service.hpp>
#include <s7/transport.hpp>

#ifndef _WIN32
#include <csignal>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

namespace json = boost::json;

constexpr const char* kProducer = "11111111-2222-3333-4444-555555555555"; // s7_runtime_node
constexpr const char* kEmbedded = "33333333-4444-5555-6666-777777777777"; // s7_runtime_node_b
constexpr const char* kStudioKeyPurposeOid = "2.25.4266950079767543379770189370854073200";
constexpr const char* kStream = "4c3b2a19-0f8e-4d7c-9b6a-5e4d3c2b1a09";

void expect(const bool condition, const std::string& what)
{
    if (!condition) throw std::runtime_error("Check failed: " + what);
}

std::string cert(const std::string& name)
{
    return (std::filesystem::path(S7_TEST_CERT_DIR) / name).string();
}

std::filesystem::path temp_dir(const std::string& label)
{
    auto dir = std::filesystem::temp_directory_path() / ("s7-embedded-" + label + "-" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(dir);
    return dir;
}

s7::transport::TlsConfig tls(const std::string& name)
{
    return {.enabled = true, .cert_file = cert(name + ".cert.pem"), .key_file = cert(name + ".key.pem"),
            .ca_file = cert("s7_root_ca.cert.pem")};
}

#ifndef _WIN32
std::uint16_t free_port()
{
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof address);
    socklen_t size = sizeof address;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size);
    ::close(fd);
    return ntohs(address.sin_port);
}

// The headless producer node: serves its control plane and data over mTLS until killed.
[[noreturn]] void run_producer(const std::uint16_t port, const std::filesystem::path& state)
{
    try {
        s7::register_builtin_elements(s7::ElementRegistry::instance());
        s7::register_net_elements(s7::ElementRegistry::instance());
        auto definition = s7::JsonSchemaLoader::load_from_json(json::parse(R"({"name":"producer","elements":[]})"));
        definition.server.enabled = true;
        definition.server.port = port;
        definition.server.tls = tls("s7_runtime_node");
        definition.server.tls.require_client_cert = true;
        definition.control = {.studio_key_purpose_oid = kStudioKeyPurposeOid,
                              .studio_certificate_sha256 =
                                  s7::transport::inspect_certificate_file(cert("s7_studio.cert.pem")).fingerprint_sha256};
        definition.clock.assume_synchronized = true;
        s7::RuntimeService producer{definition, state};
        producer.initialize_graph();
        static_cast<void>(producer.start_websocket_server());
        std::atomic<bool> stop{false};
        std::ostringstream out;
        static_cast<void>(producer.serve(stop, std::chrono::steady_clock::now() + std::chrono::seconds(60), out, std::cerr));
    } catch (const std::exception& ex) {
        std::cerr << "producer: " << ex.what() << '\n';
    }
    std::_Exit(0);
}
#endif

} // namespace

int main()
try {
#ifdef _WIN32
    std::cout << "embedded node smoke: POSIX only (forks a producer process)\n";
    return 77;
#else
    const auto port = free_port();
    const auto producer_state = temp_dir("producer");
    const auto embedded_state = temp_dir("embedded");
    const pid_t child = ::fork();
    if (child == 0) run_producer(port, producer_state);
    struct Cleanup {
        pid_t child;
        std::filesystem::path a, b;
        ~Cleanup()
        {
            ::kill(child, SIGTERM);
            ::waitpid(child, nullptr, 0);
            std::filesystem::remove_all(a);
            std::filesystem::remove_all(b);
        }
    } cleanup{child, producer_state, embedded_state};

    s7::register_builtin_elements(s7::ElementRegistry::instance());
    s7::register_net_elements(s7::ElementRegistry::instance());

    // Studio's embedded node: its node certificate, outbound /data only, serving no data.
    auto definition = s7::JsonSchemaLoader::load_from_json(json::parse(R"({"name":"embedded","elements":[]})"));
    definition.client.enabled = true;
    definition.client.tls = tls("s7_runtime_node_b");
    s7::RuntimeService embedded{definition, embedded_state};
    embedded.set_serves_data(false);
    expect(embedded.runtime_instance_uuid() == kEmbedded, "the embedded node's identity is its certificate's");

    // One diagram: a counter on the producer, its explicit boundary, the receiving part on the embedded node.
    auto diagram = json::parse(R"json({
        "document_kind": "s7.diagram", "dt": 0.01,
        "runtime_nodes": [
            { "node_uuid": "11111111-2222-3333-4444-555555555555", "name": "producer", "endpoint": "wss://127.0.0.1:PORT" },
            { "node_uuid": "33333333-4444-5555-6666-777777777777", "name": "this Studio" }
        ],
        "schema": { "name": "embedded_pair", "elements": [
            { "id": "one", "type": "Constant", "params": { "value": 1 }, "node": "11111111-2222-3333-4444-555555555555" },
            { "id": "count", "type": "Accumulator", "params": {}, "node": "11111111-2222-3333-4444-555555555555" },
            { "id": "send", "type": "NetSink", "params": { "type": "F64", "stream_id": "4c3b2a19-0f8e-4d7c-9b6a-5e4d3c2b1a09" }, "node": "11111111-2222-3333-4444-555555555555" },
            { "id": "receive", "type": "NetSource", "params": { "type": "F64", "stream_id": "4c3b2a19-0f8e-4d7c-9b6a-5e4d3c2b1a09" }, "node": "33333333-4444-5555-6666-777777777777" },
            { "id": "out", "type": "Gain", "params": { "factor": 1 }, "node": "33333333-4444-5555-6666-777777777777" }
        ], "connections": [
            { "from_element": "one", "from_port": 0, "to_element": "count", "to_port": 0 },
            { "from_element": "count", "from_port": 0, "to_element": "send", "to_port": 0 },
            { "from_element": "receive", "from_port": 0, "to_element": "out", "to_port": 0 }
        ] }
    })json").as_object();
    auto& endpoint = diagram["runtime_nodes"].as_array()[0].as_object()["endpoint"];
    endpoint = std::string("wss://127.0.0.1:") + std::to_string(port);

    // Deploy: the producer only; the embedded node is paired and planned.
    s7::deployment::BeastControlRequester requester(tls("s7_studio"));
    const auto info = json::parse(embedded.handle_control_request_json(
                                      {}, R"({"type":"GET_NODE_INFO","request_id":"i","protocol_version":1})"))
                          .as_object();
    s7::deployment::DeployOptions options;
    options.activation_delay = std::chrono::milliseconds(0);
    options.local_node = s7::deployment::DeployOptions::LocalNode{kEmbedded, info};
    s7::deployment::DeployResult deployed;
    for (int attempt = 0; attempt < 50; ++attempt) { // the producer process may still be starting
        deployed = s7::deployment::deploy_diagram(diagram,
                                                  [&](const auto& node, const auto& message) { return requester(node, message); },
                                                  options);
        if (deployed.committed) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    expect(deployed.committed && deployed.nodes.size() == 1 && deployed.nodes[0].node_uuid == kProducer,
           "deployed to the producer only: " + (deployed.errors.empty() ? std::string() : deployed.errors.front()));

    // Run: the embedded node's part, receiving the producer's stream.
    s7::NodePart part;
    part.schema = s7::deployment::extract_node_schema(deployed.diagram, kEmbedded);
    part.data_peers = s7::deployment::producer_endpoints(deployed.diagram, kEmbedded);
    part.paired_boundaries = true;
    part.model_time_rate = s7::Rate{100, 1};
    expect(part.schema.at("elements").as_array()[0].at("params").at("producer_node") == kProducer,
           "the embedded NetSource is bound to the producer");
    expect(part.data_peers.size() == 1 && part.data_peers[0].node_uuid == kProducer, "the embedded node connects to the producer");
    embedded.deploy(part);
    std::vector<double> values;
    const auto result = embedded.run({.max_steps = 30, .committed = [&](const s7::NodeRuntime& graph, std::uint64_t) {
                                          const auto output = graph.real_output_of("out");
                                          embedded.with_graph([&](const s7::NodeRuntime& active) {
                                              expect(&active == &graph, "the observation callback sees the active graph");
                                          });
                                          expect(embedded.active_real_output("out") == output, "node readers see the committed sample");
                                          values.push_back(output);
                                      }},
                                     {});
    expect(result.steps == 30 && values.size() == 30, "thirty steps received");
    for (std::size_t n = 1; n < values.size(); ++n) {
        expect(values[n] == values[n - 1] + 1.0, "consecutive counter values, nothing lost or repeated");
    }
    expect(values.front() <= 1.0, "the stream from its first value");

    // A NetSink on the embedded node has no consumer and discards: it never blocks or faults.
    s7::NodePart sink;
    sink.schema = json::parse(R"({"name":"sink","elements":[
        {"id":"c","type":"Constant","params":{"value":1}},
        {"id":"s","type":"NetSink","params":{"type":"F64","stream_id":"5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a",
            "max_elements_per_packet":1,"send_log_max_packets":1,"max_block_ms":10}}],
        "connections":[{"from_element":"c","from_port":0,"to_element":"s","to_port":0}]})")
                      .as_object();
    sink.model_time_rate = s7::Rate{100, 1};
    embedded.deploy(sink);
    expect(embedded.run({.max_steps = 1000}, {}).steps == 1000, "a NetSink on the embedded node discards");
    std::cout << "embedded node smoke: OK\n";
    return 0;
#endif
} catch (const std::exception& ex) {
    std::cerr << "embedded node smoke: " << ex.what() << '\n';
    return 1;
}
