// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/audio.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/diagram_deployment.hpp>
#include <s7/json_parse.hpp>
#include <s7/net_frames.hpp>
#include <s7/runtime_service.hpp>
#include <s7/schema_library.hpp>

#include <algorithm>
#include <array>
#include <cstring>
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

struct AudioFixture {
    std::array<std::int16_t, 513> input{};
    std::vector<std::int16_t> accepted, rendered;
    std::size_t captured{};
    unsigned opened{}, stopped{}, drains{};
    bool armed{}, active{};
};

class AudioStream final : public hardware::Stream {
public:
    AudioStream(const hardware::Request& request, AudioFixture& fixture)
        : Stream([&] {
            hardware::Descriptor d;
            d.actual = request;
            d.session_id = "loop-session";
            d.clock_id = "fixture-clock";
            return d;
        }()), fixture_(fixture) {}
    ~AudioStream() override { stop(); }
private:
    void do_start() override {
        if (descriptor().actual.direction == hardware::Direction::Playback) fixture_.armed = true;
        else {
            require(fixture_.armed, "duplex capture started before playback was armed");
            fixture_.active = true;
        }
    }
    void do_stop() noexcept override { ++fixture_.stopped; }
    hardware::Transfer do_read(std::span<std::byte> buffer, std::size_t frames, hardware::Deadline,
                               std::stop_token) override {
        require(fixture_.active && frames <= fixture_.input.size() - fixture_.captured, "invalid capture request");
        std::memcpy(buffer.data(), fixture_.input.data() + fixture_.captured, frames * sizeof(std::int16_t));
        fixture_.captured += frames;
        return {frames};
    }
    hardware::Transfer do_write(std::span<const std::byte> buffer, std::size_t frames, hardware::Deadline,
                                std::stop_token) override {
        require(fixture_.active, "playback write outside active session");
        frames = std::min<std::size_t>(frames, 17);
        auto offset = fixture_.accepted.size();
        fixture_.accepted.resize(offset + frames);
        std::memcpy(fixture_.accepted.data() + offset, buffer.data(), frames * sizeof(std::int16_t));
        return {frames};
    }
    AudioFixture& fixture_;
};

class AudioDevice final : public hardware::Provider, public hardware::DuplexProvider {
public:
    explicit AudioDevice(AudioFixture& fixture) : fixture_(fixture) {}
    std::string_view id() const noexcept override { return "fixture"; }
    std::vector<hardware::DeviceInfo> devices() override { throw std::logic_error("unexpected discovery"); }
    std::unique_ptr<hardware::Stream> prepare(const hardware::Request&) override { throw std::logic_error("unexpected simplex open"); }
    hardware::DuplexStreams prepare_duplex(const hardware::Request& in, const hardware::Request& out) override {
        ++fixture_.opened;
        return {std::make_unique<AudioStream>(in, fixture_), std::make_unique<AudioStream>(out, fixture_)};
    }
    hardware::DrainResult drain_playback(hardware::Deadline, std::stop_token) override {
        ++fixture_.drains;
        fixture_.rendered = fixture_.accepted;
        return {};
    }
private:
    AudioFixture& fixture_;
};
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
    auto oversized = deployment::extract_node_schema(diagram, nodes[0].node_uuid);
    for (auto& value : oversized.at("elements").as_array()) {
        auto& e = value.as_object();
        if (e.at("id") == "uplink_send") e.at("params").as_object()["max_frames_per_packet"] = 481;
    }
    bool refused = false;
    try {
        hardware::Run invalid(Compiler::compile(SchemaLibraryLoader::build_schema(oversized)), [](auto)
            -> std::unique_ptr<hardware::Provider> { throw std::logic_error("provider resolved before admission"); });
    } catch (const std::invalid_argument& error) {
        refused = std::string_view(error.what()).contains("10 ms");
    }
    require(refused, "oversized interactive packet passed offline admission");
    auto host = compile(nodes[0].node_uuid);
    auto a = std::make_shared<transport::BeastRuntimeNetEndpoint>();
    a->set_node_uuid(nodes[0].node_uuid);
    const auto port = a->configure_server(0, credentials("s7_runtime_node"));
    struct StateDirectory {
        std::filesystem::path path = std::filesystem::temp_directory_path() / RuntimeService::create_schema_instance_uuid();
        ~StateDirectory() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    } state;
    RuntimeSchemaDefinition definition;
    definition.clock.assume_synchronized = true;
    definition.client.enabled = true;
    definition.client.url = "wss://127.0.0.1:" + std::to_string(port);
    definition.client.tls = credentials("s7_runtime_node_b");
    definition.client.node_uuid = nodes[0].node_uuid;
    RuntimeService peer{definition, state.path};
    require(peer.runtime_instance_uuid() == nodes[1].node_uuid, "unexpected peer certificate identity");
    NodePart part;
    part.schema = deployment::extract_node_schema(diagram, nodes[1].node_uuid);
    part.model_time_rate = deployment::model_time_rate(diagram);
    part.model_time_step_ns = deployment::model_time_step_ns(diagram);
    part.receive_from = nodes[1].receive_from;
    part.paired_boundaries = true;
    peer.deploy(part);
    peer.connect_websocket_client();
    require(peer.execution_timing().at("pacing") == "receive", "saved peer must be paced by its frame source");
    require(bind_network_endpoint(host, a) == 2, "host must use both explicit boundaries");
    AudioFixture fixture;
    fixture.input[0] = 16384;
    fixture.input[511] = -8192;
    hardware::Run owner(std::move(host), [&](auto) { return std::make_unique<AudioDevice>(fixture); });
    std::atomic<bool> stop{false};
    std::ostringstream log, errors_log;
    auto processing = std::async(std::launch::async, [&] {
        return peer.serve(stop, std::chrono::steady_clock::now() + std::chrono::seconds(5), log, errors_log);
    });
    hardware::RunDeadlines timing;
    const auto result = owner.execute(fixture.input.size(), std::chrono::seconds(1), timing, {}, [&](auto step) {
        require(owner.runtime().output_of<SignalType::I16>("capture") == fixture.input[step - 1],
                "capture observation did not match the committed return step");
        if ((step - 1) % 64 == 0) {
            const auto statuses = a->stream_statuses();
            const auto sender = std::ranges::find(statuses, transport::StreamRole::Producer, &transport::StreamStatus::role);
            require(sender != statuses.end() && sender->elements == fixture.captured,
                    "playback began before all captured frames were sent");
        }
    });
    stop = true;
    require(processing.get().steps == fixture.input.size() && result.status == hardware::Status::Ok &&
            result.graph_frames == fixture.input.size() && result.transferred_frames == result.graph_frames &&
            result.playback_frames == result.graph_frames, "end-to-end frame count mismatch");
    require(fixture.opened == 1 && fixture.stopped == 2 && fixture.drains == 1 &&
            timing.capture.calls == 9 && timing.playback.calls == 33 && timing.drain.calls == 1,
            "duplex ownership, partial writes or final drain differed");
    for (auto sample : fixture.rendered) std::cout << sample << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
