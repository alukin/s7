// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <s7/audio.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/canonical_json.hpp>
#include <s7/diagram_deployment.hpp>
#include <s7/json_parse.hpp>
#include <s7/net_frames.hpp>
#include <s7/runtime_service.hpp>
#include <s7/schema_library.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <numbers>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>

using namespace s7;

namespace {
void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

transport::TlsConfig credentials(const std::string& dir, const std::string& name)
{
    transport::TlsConfig tls;
    tls.enabled = true;
    tls.cert_file = dir + "/" + name + ".cert.pem";
    tls.key_file = dir + "/" + name + ".key.pem";
    tls.ca_file = dir + "/s7_root_ca.cert.pem";
    return tls;
}

struct AudioFixture {
    std::vector<std::int16_t> input = std::vector<std::int16_t>(513);
    using Clock = std::chrono::steady_clock;
    bool measure{}, strict_schedule{};
    static constexpr std::size_t write_limit = 17;
    std::size_t read_limit{SIZE_MAX};
    std::size_t block_frames{}, return_latency{};
    struct CaptureWait {
        Clock::time_point due, entered, returned;
    };
    const char* capture_trace_path{};
    std::vector<CaptureWait> capture_waits;
    std::vector<Clock::time_point> capture_returns;
    std::vector<std::int64_t> source_to_playback_ns;
    std::uint64_t emergency_at_stop{};
    Clock::time_point origin, capture_due, read_done, first_commit;
    std::vector<std::int64_t> round_trip_ns, completion_ns, first_commit_ns, remaining_ns;
    std::vector<std::int16_t> accepted, rendered;
    std::size_t captured{};
    unsigned opened{}, stopped{}, drains{};
    std::function<void()> check_before_start;
    bool armed{}, active{};
};

// Nearest-rank percentiles over completed blocks after the warmup.
boost::json::object distribution(std::vector<std::int64_t>& samples, std::size_t warmup, int block)
{
    const auto first = samples.begin() + warmup;
    const auto count = samples.size() - warmup;
    std::sort(first, samples.end());
    const auto percentile = [&](std::size_t permille) {
        return first[(count * permille + 999) / 1000 - 1];
    };
    const auto period = std::int64_t(block) * 1'000'000'000 / 48000;
    return {{"p50_ns", percentile(500)}, {"p99_ns", percentile(990)}, {"p999_ns", percentile(999)},
            {"max_ns", samples.back()}, {"over_period", std::count_if(first, samples.end(), [&](auto ns) { return ns > period; })}};
}

std::string pcm_digest(const std::vector<std::int16_t>& samples) {
    std::vector<std::uint8_t> pcm;
    wire::encode_elements(SignalType::I16, samples.data(), samples.size(), pcm);
    return sha256_hex({reinterpret_cast<const char*>(pcm.data()), pcm.size()});
}

boost::json::array packet_events(const transport::BeastRuntimeNetEndpoint& endpoint, AudioFixture::Clock::time_point origin)
{
    const auto ns = [](auto duration) { return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count(); };
    boost::json::array events;
    for (const auto& e : endpoint.frame_trace()) {
        using Kind = transport::FrameTraceEvent::Kind;
        const char* kind = "publish_lock";
        switch (e.kind) {
        case Kind::Publish: break;
        case Kind::QueuedForWrite: kind = "write_queued"; break;
        case Kind::WriteCompleted: kind = "write_completed"; break;
        case Kind::Sealed: kind = "sealed"; break;
        case Kind::Admitted: kind = "admitted"; break;
        case Kind::Wait: kind = "receive_wait"; break;
        case Kind::MissedReadLock: kind = "missed_read_lock"; break;
        }
        boost::json::object event{{"kind", kind}, {"stream", wire::to_string(e.stream_id)}, {"first_frame", e.first_frame}, {"frames", e.frames},
                                  {"start_ns", ns(e.start - origin)}, {"end_ns", ns(e.end - origin)}};
        if (e.deadline != AudioFixture::Clock::time_point{} && e.deadline != AudioFixture::Clock::time_point::max())
            event["deadline_ns"] = ns(e.deadline - origin);
        if (e.kind == Kind::QueuedForWrite || e.kind == Kind::WriteCompleted) {
            event["queued_writes_at_enqueue"] = e.queued_writes;
            event["replay_packets_at_enqueue"] = e.replay_packets;
        }
        events.emplace_back(std::move(event));
    }
    return events;
}

#include "audio_loop_physical_fixture.inc"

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
    std::uint64_t emergency_output_frames() const noexcept override { return emergency_; }
private:
    hardware::Status do_start(hardware::Deadline, std::stop_token) override {
        if (descriptor().actual.direction == hardware::Direction::Playback) {
            if (fixture_.check_before_start) fixture_.check_before_start();
            fixture_.armed = true;
        } else {
            require(fixture_.armed, "duplex capture started before playback was armed");
            fixture_.active = true;
        }
        return hardware::Status::Ok;
    }
    void do_stop() noexcept override {
        ++fixture_.stopped;
        if (descriptor().actual.direction == hardware::Direction::Playback) emergency_ = fixture_.emergency_at_stop;
    }
    hardware::Transfer do_read(std::span<std::byte> buffer, std::size_t frames, hardware::Deadline,
                               std::stop_token) override {
        frames = std::min(frames, fixture_.read_limit);
        require(fixture_.active && frames <= fixture_.input.size() - fixture_.captured, "invalid capture request");
        if (fixture_.measure) {
            if (!fixture_.captured) fixture_.origin = AudioFixture::Clock::now();
            fixture_.capture_due = fixture_.origin + std::chrono::nanoseconds(fixture_.captured * 1'000'000'000ULL / 48000);
            if (fixture_.capture_trace_path) {
                auto& wait = fixture_.capture_waits.emplace_back();
                wait.due = fixture_.capture_due;
                wait.entered = AudioFixture::Clock::now();
                std::this_thread::sleep_until(wait.due);
                wait.returned = AudioFixture::Clock::now();
            } else {
                std::this_thread::sleep_until(fixture_.capture_due);
            }
        }
        std::memcpy(buffer.data(), fixture_.input.data() + fixture_.captured, frames * sizeof(std::int16_t));
        fixture_.captured += frames;
        if (fixture_.measure) {
            fixture_.read_done = AudioFixture::Clock::now();
            fixture_.capture_returns.push_back(fixture_.read_done);
        }
        return {frames};
    }
    hardware::Transfer do_write(std::span<const std::byte> buffer, std::size_t frames, hardware::Deadline,
                                std::stop_token) override {
        require(fixture_.active, "playback write outside active session");
        if (!fixture_.measure) frames = std::min(frames, AudioFixture::write_limit);
        auto offset = fixture_.accepted.size();
        fixture_.accepted.resize(offset + frames);
        std::memcpy(fixture_.accepted.data() + offset, buffer.data(), frames * sizeof(std::int16_t));
        if (fixture_.measure && fixture_.accepted.size() == fixture_.captured) {
            const auto done = AudioFixture::Clock::now();
            // Pair the last rendered sample with the capture read that supplied
            // it, even when the delay is not a multiple of the device block.
            auto age = std::chrono::nanoseconds::zero();
            if (fixture_.accepted.size() > fixture_.return_latency) {
                const auto source = fixture_.accepted.size() - 1 - fixture_.return_latency;
                age = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    done - fixture_.capture_returns.at(source / fixture_.block_frames));
            }
            fixture_.source_to_playback_ns.push_back(age.count());
            fixture_.round_trip_ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(done - fixture_.read_done).count());
            fixture_.completion_ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(done - fixture_.capture_due).count());
            fixture_.first_commit_ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(fixture_.first_commit - fixture_.read_done).count());
            fixture_.remaining_ns.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(done - fixture_.first_commit).count());
            if (fixture_.strict_schedule && fixture_.completion_ns.back() >
                static_cast<std::int64_t>(fixture_.block_frames) * 1'000'000'000 / 48000)
                return {frames, hardware::Status::Timeout};
        }
        return {frames};
    }
    AudioFixture& fixture_;
    std::uint64_t emergency_{};
};

class AudioDevice final : public hardware::Provider, public hardware::DuplexProvider {
public:
    explicit AudioDevice(AudioFixture& fixture) : fixture_(fixture) {}
    std::string_view id() const noexcept override { return "fixture"; }
    std::vector<hardware::DeviceInfo> devices() override { throw std::logic_error("unexpected discovery"); }
    std::unique_ptr<hardware::Stream> prepare(const hardware::Request&) override { throw std::logic_error("unexpected simplex open"); }
    hardware::DuplexStreams prepare_duplex(const hardware::Request& in, const hardware::Request& out) override {
        ++fixture_.opened;
        fixture_.block_frames = in.block_frames;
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
    // Both processes use the same diagram and packet settings. Only the
    // capture host measures elapsed time, so wall clocks need no alignment.
    const bool remote_host = argc >= 8 && std::string_view(argv[argc - 4]) == "--host";
    const bool remote_peer = argc >= 8 && std::string_view(argv[argc - 4]) == "--peer";
    std::string address = "127.0.0.1", cert_dir = S7_TEST_CERT_DIR;
    unsigned short port = 0;
    if (remote_host || remote_peer) {
        address = argv[argc - 3];
        const std::string_view port_text = argv[argc - 2];
        const auto end = port_text.data() + port_text.size();
        const auto parsed = std::from_chars(port_text.data(), end, port);
        require(parsed.ec == std::errc{} && parsed.ptr == end && port, "expected TCP port 1 to 65535");
        cert_dir = argv[argc - 1];
        argc -= 4;
    }
    bool batch = false, trace_frames = false, physical = false;
    while (argc > 2) {
        const std::string_view option = argv[argc - 1];
        if (option == "--batch") batch = true;
        else if (option == "--physical") physical = true;
        else if (option == "--trace") trace_frames = true;
        else break;
        --argc;
    }
    const std::string_view timing_mode = (argc == 4 || argc == 5) ? argv[2] : "";
    const bool soak = timing_mode == "--measure-soak" || timing_mode == "--strict-soak";
    const bool strict = timing_mode == "--strict" || timing_mode == "--strict-soak";
    const bool measure = strict || soak || timing_mode == "--measure";
    require(!(remote_host || remote_peer) || measure, "split host/peer requires a timing run");
    const bool stall_uplink = argc == 3 && std::string_view(argv[2]) == "--stall-uplink";
    const bool stall = stall_uplink || (argc == 3 && std::string_view(argv[2]) == "--stall-return");
    require(argc == 2 || measure || stall, "expected diagram [--measure|--measure-soak|--strict|--strict-soak 64|128|256 [packet_frames] [--batch] [--trace] [--host|--peer address port cert_dir] | --stall-return | --stall-uplink]");
    const std::string_view size = measure ? argv[3] : "64";
    require(size == "64" || size == "128" || size == "256", "unsupported block size");
    const int block = std::stoi(std::string(size));
    int packet_frames = block;
    if (measure && argc == 5) {
        const std::string_view value = argv[4];
        const auto end = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, packet_frames);
        require(parsed.ec == std::errc{} && parsed.ptr == end && packet_frames > 0 && packet_frames <= 480,
                "packet size must be 1 to 480 frames at 48 kHz");
    }
    constexpr std::size_t warmup = 128;
    const std::size_t measured_blocks = soak ? 600 * 48000 / block : 4096;
    const auto peer_timeout = std::chrono::seconds(soak ? 660 : measure ? 120 : 5);
    if (physical) {
        require(remote_host && strict && batch, "--physical requires --strict or --strict-soak, --batch and --host");
        require(std::getenv("S7_TEST_AUDIO_DEVICE") && std::getenv("S7_TEST_AUDIO_LATENCY_FRAMES") &&
                std::getenv("S7_TEST_AUDIO_OUTPUT_DIR"), "physical fixture requires an explicit device, latency and output directory");
    }
    auto& registry = ElementRegistry::instance();
    register_builtin_elements(registry);
    register_net_elements(registry);
    audio::register_elements(registry);
    std::ifstream file(argv[1]);
    const auto saved_diagram = parse_json(std::string(std::istreambuf_iterator<char>(file), {})).as_object();
    auto diagram = saved_diagram;
    if (measure || (stall && !stall_uplink)) {
        // Exercise the receive wait with a short 64-frame read. A full 10 ms
        // device period leaves time to open the sender on a busy test host.
        const auto device_block = measure ? block : 480;
        for (auto& item : diagram.at("schema").as_object().at("elements").as_array()) {
            auto& params = item.as_object().at("params").as_object();
            if (params.contains("block_frames")) {
                params["block_frames"] = device_block;
                params["queue_frames"] = 4 * device_block;
            }
            if (!measure) continue;
            const auto& type = item.as_object().at("type");
            if (params.contains("max_frames_per_packet") || (argc == 5 && (type == "NetFrameSource" || type == "NetFrameSink")))
                params["max_frames_per_packet"] = packet_frames;
        }
    }
    if (stall_uplink) {
        for (auto& item : diagram.at("schema").as_object().at("elements").as_array()) {
            auto& element = item.as_object();
            if (element.at("id") == "uplink_send" || element.at("id") == "uplink_receive") {
                auto& params = element.at("params").as_object();
                params["max_frames_per_packet"] = 1;
                params["window_packets"] = 1;
                params["max_block_ms"] = 1000;
            }
        }
    }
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
    const auto latency = dynamic_cast<const NetFrameSource&>(*host.elements.at("return_receive")).latency_samples();
    boost::json::object measured_streams;
    if (measure) {
        for (const auto& [id, element] : host.elements) {
            if (const auto* boundary = dynamic_cast<const NetFrameElement*>(element.get())) {
                const auto& config = boundary->frame_config();
                measured_streams[boundary->sends_frames() ? "uplink" : "return"] = boost::json::object{
                    {"max_frames_per_packet", config.descriptor.max_frames_per_packet},
                    {"max_batch_latency_ms", config.max_batch_latency.count()},
                    {"window_packets", config.descriptor.window_packets}};
            }
        }
    }
    std::shared_ptr<transport::BeastRuntimeNetEndpoint> a;
    if (!remote_peer) {
        a = std::make_shared<transport::BeastRuntimeNetEndpoint>(transport::TransportLimits{.trace_frames = trace_frames});
        a->set_node_uuid(nodes[0].node_uuid);
        port = a->configure_server(port, credentials(cert_dir, "s7_runtime_node"), address);
    }
    struct StateDirectory {
        std::filesystem::path path = std::filesystem::temp_directory_path() / RuntimeService::create_schema_instance_uuid();
        ~StateDirectory() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    } state;
    RuntimeSchemaDefinition definition;
    definition.clock.assume_synchronized = true;
    definition.client.enabled = true;
    definition.client.url = "wss://" + (address.contains(':') ? "[" + address + "]" : address) + ":" + std::to_string(port);
    definition.client.tls = credentials(cert_dir, "s7_runtime_node_b");
    definition.client.node_uuid = nodes[0].node_uuid;
    std::unique_ptr<RuntimeService> peer;
    NodePart part;
    part.schema = deployment::extract_node_schema(diagram, nodes[1].node_uuid);
    part.model_time_rate = deployment::model_time_rate(diagram);
    part.model_time_step_ns = deployment::model_time_step_ns(diagram);
    part.receive_from = nodes[1].receive_from;
    part.paired_boundaries = true;
    if (remote_host) {
        std::cerr << "waiting for benchmark peer on port " << port << std::endl;
        const auto until = AudioFixture::Clock::now() + std::chrono::seconds(60);
        while (!a->stats().data_connections) {
            require(AudioFixture::Clock::now() < until, "timed out waiting for benchmark peer");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    } else {
        peer = std::make_unique<RuntimeService>(definition, state.path, transport::TransportLimits{.trace_frames = trace_frames});
        require(peer->runtime_instance_uuid() == nodes[1].node_uuid, "unexpected peer certificate identity");
        peer->deploy(part);
        peer->connect_websocket_client();
        require(peer->execution_timing().at("pacing") == "receive", "saved peer must be paced by its frame source");
    }
    if (remote_peer) {
        const auto target = (warmup + measured_blocks) * block;
        std::atomic<bool> stop{false};
        std::jthread monitor([&](std::stop_token token) {
            // Keep the return sender alive until the capture host has received
            // its last sample and closed its connection.
            while (!token.stop_requested() && peer->network_endpoint()->stats().data_connections != 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stop = true;
        });
        const auto served = peer->serve(stop, AudioFixture::Clock::now() + peer_timeout, std::cout, std::cerr);
        if (trace_frames && served.steps != target) {
            const auto endpoint = std::dynamic_pointer_cast<transport::BeastRuntimeNetEndpoint>(peer->network_endpoint());
            std::cerr << boost::json::object{{"peer_steps", served.steps},
                {"events", packet_events(*endpoint, AudioFixture::Clock::now())}} << '\n';
        }
        require(served.steps == target, "benchmark peer processed the wrong frame count");
        return 0;
    }
    require(bind_network_endpoint(host, a) == 2, "host must use both explicit boundaries");
    if (physical) {
        const auto frames = (warmup + measured_blocks) * block;
        Bench bench(frames);
        dynamic_cast<NetFrameSink&>(*host.elements.at("uplink_send")).enable_block_publishing();
        hardware::Run owner(std::move(host), [&](auto) { return std::make_unique<BenchDevice>(bench); });
        try {
            const auto result = owner.execute(frames, std::chrono::seconds(1));
            std::cerr << hardware::to_string(result.status) << " " << result.frame_counts()
                      << " native_error=" << result.native_error << '\n';
            require(result.status == hardware::Status::Ok && result.playback_frames == frames &&
                    result.emergency_output_frames == 0, "physical run failed");
            const auto until = Bench::Clock::now() + std::chrono::seconds(2);
            for (;;) {
                const auto states = a->stream_statuses();
                if (std::ranges::any_of(states, [&](const auto& st) {
                    return st.role == transport::StreamRole::Consumer && st.elements + st.buffered_elements == frames;
                })) break;
                require(Bench::Clock::now() < until, "return stream incomplete");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        } catch (...) {
            std::ofstream evidence(std::filesystem::path(std::getenv("S7_TEST_AUDIO_OUTPUT_DIR")) / "transport.json");
            const auto origin = Bench::Clock::now();
            evidence << boost::json::object{
                {"origin_monotonic_ns", std::chrono::duration_cast<std::chrono::nanoseconds>(origin.time_since_epoch()).count()},
                {"events", packet_events(*a, origin)}};
            bench.save();
            throw;
        }
        bench.save();
        return 0;
    }
    AudioFixture fixture;
    if (measure) {
        require(latency <= warmup * block, "timing warmup must cover the return delay");
        fixture.measure = true;
        fixture.strict_schedule = strict;
        fixture.return_latency = latency;
        fixture.capture_trace_path = std::getenv("S7_TEST_CAPTURE_TRACE");
        if (fixture.capture_trace_path) fixture.capture_waits.reserve(warmup + measured_blocks);
        fixture.capture_returns.reserve(warmup + measured_blocks);
        fixture.source_to_playback_ns.reserve(warmup + measured_blocks);
        fixture.input.resize((warmup + measured_blocks) * block);
        fixture.accepted.reserve(fixture.input.size());
        fixture.round_trip_ns.reserve(warmup + measured_blocks);
        fixture.completion_ns.reserve(warmup + measured_blocks);
        fixture.first_commit_ns.reserve(warmup + measured_blocks);
        fixture.remaining_ns.reserve(warmup + measured_blocks);
        for (std::size_t i = 0; i < fixture.input.size(); ++i)
            fixture.input[i] = static_cast<std::int16_t>(12000 * std::sin(2 * std::numbers::pi * 997 * i / 48000));
    } else {
        fixture.input[0] = 16384;
        fixture.input[511] = -8192;
    }
    const auto device = [&](auto) { return std::make_unique<AudioDevice>(fixture); };
    if (batch) dynamic_cast<NetFrameSink&>(*host.elements.at("uplink_send")).enable_block_publishing();
    if (stall) {
        // The connected peer is idle until the operator replaces both graph parts.
        hardware::Run stalled(std::move(host), device);
        fixture.input[0] = -12345;
        fixture.read_limit = 64;
        const auto primed = stall_uplink ? 0 : latency;
        fixture.input.resize(std::max(fixture.input.size(), primed + 64));
        fixture.emergency_at_stop = 17; // synthetic provider reports the final callback after stopping
        const auto started = std::chrono::steady_clock::now();
        bool missed = false;
        try {
            static_cast<void>(stalled.execute(primed + 64, std::chrono::seconds(1)));
        } catch (const std::runtime_error& error) {
            const std::string_view message = error.what();
            missed = message.contains("DEADLINE_MISSED");
            require(message.contains("graph_frames=" + std::to_string(primed) + " transferred_frames=" + std::to_string(primed + 64) +
                                     " playback_frames=" + std::to_string(primed) + " emergency_output_frames=17"),
                    "run fault lost the captured prefix or the provider's final emergency-output count");
        }
        require(missed && std::chrono::steady_clock::now() - started < std::chrono::milliseconds(750),
                "stalled boundary waited for its stream timeout instead of the capture block deadline");
        require(fixture.accepted == std::vector<std::int16_t>(primed, 0) && fixture.stopped == 2 && fixture.drains == 0,
                "late return was played or duplex session failed to abort");
        const auto statuses = a->stream_statuses();
        const auto role = stall_uplink ? transport::StreamRole::Producer : transport::StreamRole::Consumer;
        const auto failed = std::ranges::find(statuses, role, &transport::StreamStatus::role);
        require(failed != statuses.end() && failed->fault == stream::FaultCode::DeadlineMissed,
                "missing block deadline fault on the stalled boundary");
        require(stall_uplink ? failed->elements <= 2 : failed->elements == 0,
                "stalled boundary moved samples beyond its available credit");
        require(!a->recover_stream(failed->stream_id), "scalar recovery cleared a frame fault");
    }
    if (stall) {
        // Re-deploy the original graph with new IDs on the same endpoints. A
        // restarted capture must never play the discarded run's distinct prefix.
        diagram = saved_diagram;
        std::map<std::string, std::string> replacements;
        for (auto& item : diagram.at("schema").as_object().at("elements").as_array()) {
            auto& params = item.as_object().at("params").as_object();
            if (auto* stream = params.if_contains("stream_id")) {
                auto [it, inserted] = replacements.try_emplace(std::string(stream->as_string()));
                if (inserted) it->second = wire::to_string(wire::random_stream_id());
                *stream = it->second;
            }
        }
        require(replacements.size() == 2, "expected two fresh frame streams");
        const auto replacement_errors = deployment::plan_causal_schedule(diagram, registry);
        if (!replacement_errors.empty()) throw std::runtime_error(replacement_errors.front());
        part.schema = deployment::extract_node_schema(diagram, nodes[1].node_uuid);
        peer->deploy(part);
        host = compile(nodes[0].node_uuid);
        if (batch) dynamic_cast<NetFrameSink&>(*host.elements.at("uplink_send")).enable_block_publishing();
        require(bind_network_endpoint(host, a) == 2, "replacement graph lost its explicit boundaries");
        fixture = AudioFixture{};
        fixture.input[0] = 16384;
        fixture.input[511] = -8192;
    }
    if (!measure && !stall) fixture.check_before_start = [&] {
        const auto streams = a->stream_statuses();
        require(streams.size() == 2 && std::ranges::all_of(streams, [](const auto& stream) {
            return stream.state == "active" && stream.elements == 0;
        }), "duplex device started before both unused frame streams opened");
    };
    if (!measure) fixture.input.resize(513 + latency, 0); // clock the last reference sample through the return delay
    hardware::Run owner(std::move(host), device, strict ? hardware::RoundTripTiming::Strict : hardware::RoundTripTiming::MeasureOverruns);
    std::atomic<bool> stop{false};
    std::ostringstream log, errors_log;
    std::future<ServeStats> processing;
    if (peer) processing = std::async(std::launch::async, [&] {
        return peer->serve(stop, AudioFixture::Clock::now() + peer_timeout, log, errors_log);
    });
    struct StopPeer {
        std::atomic<bool>& stop;
        ~StopPeer() { stop = true; }
    } stop_peer{stop};
    hardware::RunDeadlines timing;
    const auto observe = [&](auto step) {
        if (measure) {
            if (step == fixture.captured - block + 1) fixture.first_commit = AudioFixture::Clock::now();
            return;
        }
        require(owner.runtime().output_of<SignalType::I16>("capture") == fixture.input[step - 1],
                "capture observation did not match the committed return step");
        if ((step - 1) % fixture.block_frames == 0) {
            const auto statuses = a->stream_statuses();
            const auto sender = std::ranges::find_if(statuses, [](const auto& stream) {
                return stream.role == transport::StreamRole::Producer && stream.fault == stream::FaultCode::None;
            });
            require(sender != statuses.end() && sender->elements == fixture.captured,
                    "playback began before all captured frames were sent");
        }
    };
    const auto report_strict_stop = [&] {
        if (!strict || fixture.capture_returns.empty()) return;
        const auto stopped = AudioFixture::Clock::now();
        const auto ns = [](auto duration) { return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count(); };
        boost::json::object trace{{"block_frames", block}, {"block_index", fixture.capture_returns.size() - 1},
            {"captured_frames", fixture.captured}, {"accepted_frames", fixture.accepted.size()},
            {"capture_lateness_ns", ns(fixture.read_done - fixture.capture_due)},
            {"read_to_stop_report_ns", ns(stopped - fixture.read_done)}};
        if (fixture.accepted.size() == fixture.captured && !fixture.completion_ns.empty())
            trace["scheduled_to_playback_ns"] = fixture.completion_ns.back();
        if (fixture.first_commit >= fixture.read_done)
            trace["read_to_first_commit_ns"] = ns(fixture.first_commit - fixture.read_done);
        for (const auto& stream : a->stream_statuses()) {
            boost::json::object state{{"elements", stream.elements}, {"buffered_elements", stream.buffered_elements},
                                      {"send_log_packets", stream.send_log_depth}, {"packets", stream.packets}};
            for (const auto& fault : stream.recent_faults)
                if (fault.code == stream::FaultCode::DeadlineMissed) state["deadline_detail"] = fault.detail;
            trace[stream.role == transport::StreamRole::Producer ? "uplink" : "return"] = std::move(state);
        }
        if (trace_frames) {
            trace["events"] = packet_events(*a, fixture.read_done);
        }
        trace["accepted_pcm16le_sha256"] = pcm_digest(fixture.accepted);
        std::cerr << trace << '\n';
    };
    // Write the optional trace only after capture stops, including on strict failures.
    const auto write_capture_trace = [&] {
        if (!fixture.capture_trace_path) return;
        std::ofstream out(fixture.capture_trace_path);
        out << "block,enter_minus_due_ns,return_minus_due_ns,read_minus_due_ns,playback_minus_due_ns\n";
        for (std::size_t i = 0; i < fixture.capture_returns.size(); ++i) {
            const auto& wait = fixture.capture_waits.at(i);
            const auto offset = [&](auto t) {
                return std::chrono::duration_cast<std::chrono::nanoseconds>(t - wait.due).count();
            };
            out << i << ',' << offset(wait.entered) << ',' << offset(wait.returned) << ','
                << offset(fixture.capture_returns[i]) << ',';
            if (i < fixture.completion_ns.size()) out << fixture.completion_ns[i];
            out << '\n';
        }
        out.close();
        require(out.good(), "could not write capture wait trace");
    };
    hardware::RunStats result;
    try {
        result = owner.execute(fixture.input.size(), std::chrono::seconds(1), timing, {}, observe);
    } catch (...) {
        report_strict_stop();
        write_capture_trace();
        throw;
    }
    if (result.status != hardware::Status::Ok) report_strict_stop();
    write_capture_trace();
    if (result.status != hardware::Status::Ok || result.graph_frames != fixture.input.size() ||
        result.transferred_frames != result.graph_frames || result.playback_frames != result.graph_frames)
        throw std::runtime_error(std::string("duplex run ended with ") + hardware::to_string(result.status) +
                                 " " + result.frame_counts());
    if (latency) {
        // Finite horizon: the last delayed returns are still in flight. Verify
        // that they reach the bounded queue before disconnecting the test peer.
        const auto until = AudioFixture::Clock::now() + std::chrono::seconds(2);
        for (;;) {
            const auto streams = a->stream_statuses();
            const auto complete = std::ranges::any_of(streams, [&](const auto& status) {
                return status.role == transport::StreamRole::Consumer &&
                       status.elements + status.buffered_elements == fixture.input.size();
            });
            if (complete) break;
            require(AudioFixture::Clock::now() < until, "final delayed returns never arrived");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    stop = true;
    if (processing.valid()) require(processing.get().steps == fixture.input.size(), "peer step count mismatch");
    if (measure) {
        require(fixture.round_trip_ns.size() == warmup + measured_blocks && fixture.rendered.size() == fixture.input.size(),
                "incomplete timing run");
        for (const auto& stream : a->stream_statuses()) {
            const auto delayed_frames = stream.role == transport::StreamRole::Consumer ? latency : 0;
            require(stream.elements == fixture.input.size() - delayed_frames && stream.packets > 0, "incomplete measured mono stream");
            auto& config = measured_streams.at(stream.role == transport::StreamRole::Producer ? "uplink" : "return").as_object();
            config["packets_including_warmup"] = stream.packets;
        }
        const auto digest = pcm_digest(fixture.rendered);
        std::vector<std::int64_t> capture_lateness;
        capture_lateness.reserve(fixture.completion_ns.size());
        for (std::size_t i = 0; i < fixture.completion_ns.size(); ++i)
            capture_lateness.push_back(fixture.completion_ns[i] - fixture.round_trip_ns[i]);
        const auto period_ns = std::int64_t(block) * 1'000'000'000 / 48000;
        const auto missed = std::ranges::count_if(fixture.completion_ns, [period_ns](auto ns) { return ns > period_ns; });
        std::cout << boost::json::object{{"block_frames", block}, {"warmup_blocks", warmup}, {"measured_blocks", measured_blocks},
            {"rendered_pcm16le_sha256", digest}, {"return_latency_samples", latency},
            {"block_publishing", batch}, {"scheduled_misses_including_warmup", missed}, {"streams", std::move(measured_streams)},
            {"capture_lateness", distribution(capture_lateness, warmup, block)},
            {"source_read_to_playback", distribution(fixture.source_to_playback_ns, warmup, block)},
            {"read_to_first_commit", distribution(fixture.first_commit_ns, warmup, block)},
            {"first_commit_to_playback", distribution(fixture.remaining_ns, warmup, block)},
            {"read_to_playback", distribution(fixture.round_trip_ns, warmup, block)}, {"scheduled_to_playback", distribution(fixture.completion_ns, warmup, block)}} << '\n';
        require(!strict || !missed, "strict scheduled capture-to-playback deadline missed");
        return 0;
    }
    const auto writes_for = [](std::size_t frames) {
        return (frames + AudioFixture::write_limit - 1) / AudioFixture::write_limit;
    };
    const auto full = fixture.input.size() / fixture.block_frames;
    const auto tail = fixture.input.size() % fixture.block_frames;
    require(fixture.opened == 1 && fixture.stopped == 2 && fixture.drains == 1 &&
            timing.capture.calls == full + (tail != 0) &&
            timing.playback.calls == full * writes_for(fixture.block_frames) + writes_for(tail) && timing.drain.calls == 1,
            "duplex ownership, partial writes or final drain differed");
    for (auto sample : fixture.rendered) std::cout << sample << '\n';
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
