// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/audio.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/diagram_deployment.hpp>
#include <s7/json_parse.hpp>
#include <s7/net_frames.hpp>
#include <s7/schema_library.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <future>
#include <iostream>

using namespace s7;

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

transport::TlsConfig credentials(const std::string& name)
{
    const std::string dir = S7_TEST_CERT_DIR;
    transport::TlsConfig tls;
    tls.enabled = true;
    tls.cert_file = dir + "/" + name + ".cert.pem";
    tls.key_file = dir + "/" + name + ".key.pem";
    tls.ca_file = dir + "/s7_root_ca.cert.pem";
    return tls;
}
}

int main(int argc, char** argv) try {
    require(argc == 2, "expected the saved loop diagram");
    auto& registry = ElementRegistry::instance();
    register_builtin_elements(registry);
    register_net_elements(registry);
    audio::register_elements(registry);
    std::ifstream file(argv[1]);
    auto diagram = parse_json(std::string(std::istreambuf_iterator<char>(file), {})).as_object();
    const auto errors = deployment::plan_causal_schedule(diagram, registry);
    if (!errors.empty()) throw std::runtime_error(errors.front());
    const auto nodes = deployment::parse_runtime_nodes(diagram);
    require(nodes.size() == 2, "expected the audio host and equalizer peer");
    auto compile = [&](const std::string& node) {
        return Compiler::compile(SchemaLibraryLoader::build_schema(deployment::extract_node_schema(diagram, node)));
    };
    auto host = compile(nodes[0].node_uuid);
    auto graph = compile(nodes[1].node_uuid);
    auto a = std::make_shared<transport::BeastRuntimeNetEndpoint>();
    auto b = std::make_shared<transport::BeastRuntimeNetEndpoint>();
    a->set_node_uuid(nodes[0].node_uuid);
    b->set_node_uuid(nodes[1].node_uuid);
    const auto port = a->configure_server(0, credentials("s7_runtime_node"));
    b->configure_client("wss://127.0.0.1:" + std::to_string(port), credentials("s7_runtime_node_b"),
                        true, nodes[0].node_uuid);
    const auto& send = dynamic_cast<const NetFrameSink&>(*host.elements.at("uplink_send")).frame_config();
    const auto& receive = dynamic_cast<const NetFrameSource&>(*host.elements.at("return_receive")).frame_config();
    const auto tx = a->open_frame_producer(send);
    const auto rx = a->open_frame_consumer(receive);
    require(bind_network_endpoint(graph, b) == 2, "both explicit peer boundaries must bind to node B");
    NodeRuntime peer(std::move(graph));

    // Node A supplies a finite capture block and waits for its return. Node B
    // uses the actual saved scalar graph and keeps its filter state across blocks.
    constexpr std::size_t frames = 513;
    std::array<std::int16_t, frames> input{}, output{};
    input[0] = 16384;
    input[511] = -8192;
    const auto block = send.descriptor.max_frames_per_packet;
    require(block == 64 && receive.descriptor.max_frames_per_packet == block, "unexpected loop packet size");
    auto processing = std::async(std::launch::async, [&] {
        for (std::size_t frame = 0; frame < frames; ++frame) peer.step();
        return peer.step_count();
    });
    for (std::size_t start = 0; start < frames; start += block) {
        const auto count = std::min<std::size_t>(block, frames - start);
        const auto sent = a->publish_frames(tx, input.data() + start, count);
        require(sent.frames == count && sent.status == frames::Status::Ok, "capture publish failed");
        std::size_t done = 0;
        while (done < count) {
            const auto got = a->receive_frames(rx, output.data() + start + done, count - done);
            require(got.frames && got.status == frames::Status::Ok, "equalizer return incomplete");
            done += got.frames;
        }
    }
    require(processing.get() == frames, "peer committed the wrong number of steps");
    for (auto sample : output) std::cout << sample << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
