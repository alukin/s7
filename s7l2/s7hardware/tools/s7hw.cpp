// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "capture_replay.hpp"
#include <s7/audio.hpp>
#include <s7/io.hpp>
#include <s7/json_parse.hpp>
#if defined(S7_WITH_SDR)
#include <s7/sdr.hpp>
#include "radio.hpp"
#endif
#include <s7/hardware_plugin.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/compiler.hpp>
#include <s7/schema_library.hpp>
#include <charconv>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <thread>
namespace {
// SIGINT/SIGTERM count. The first cancels the run. A second one, or a backend
// that has not returned within cancel_grace of the first, ends the process
// without releasing the backend: a native call can ignore cancellation.
std::atomic<int> interrupts{0};
static_assert(std::atomic<int>::is_always_lock_free);
constexpr auto cancel_grace = std::chrono::seconds(2);
// --devices prints one tab-separated row per device. Driver-supplied names can
// hold line breaks or tabs (Windows WDM-KS resource strings): print spaces.
std::string one_field(std::string text) {
    for (auto& c : text) if (static_cast<unsigned char>(c) < 0x20 || c == '\x7f') c = ' ';
    return text;
}
const char* support_name(s7::hardware::Support s) {
    switch (s) {
    case s7::hardware::Support::Supported: return "supported";
    case s7::hardware::Support::Unsupported: return "unsupported";
    default: return "unknown";
    }
}
std::uint64_t positive(std::string_view s) {
    std::uint64_t n=0; auto p=std::from_chars(s.data(),s.data()+s.size(),n);
    if (p.ec!=std::errc{} || p.ptr!=s.data()+s.size() || !n) throw std::invalid_argument("--frames requires a positive integer");
    return n;
}
void bind_capture_input(boost::json::value& schema, const char* boundary, const std::string& backend, const std::string& device) {
    int sources = 0;
    for (auto& element : schema.at("elements").as_array()) {
        if (element.at("type") != boundary) continue;
        ++sources;
        auto& params = element.at("params").as_object();
        params["backend"] = backend;
        params["device"] = device;
    }
    if (sources != 1) throw std::invalid_argument(std::string("input binding requires one top-level ")+boundary);
}

}
int main(int argc,char** argv) {
    try {
        std::string mode,file,backend;
        std::optional<std::pair<std::string,std::string>> capture_input;
        std::optional<std::string> recording, destination;
        const s7::hardware::CaptureProfile* profile = nullptr;
        auto select_profile = [&](const s7::hardware::CaptureProfile& selected) {
            if (profile && profile != &selected) throw std::invalid_argument("cannot mix audio and I/Q capture modes");
            profile = &selected;
        };
        std::uint64_t frames=0;
        std::vector<std::filesystem::path> paths;
#if defined(S7_WITH_SDR)
        bool keep_sdr_active=false;
#endif
        for (int i=1;i<argc;++i) {
            const std::string arg=argv[i];
            auto value=[&]()->std::string { if (++i>=argc) throw std::invalid_argument("missing value for "+arg); return argv[i]; };
            if (arg=="--help") {
                std::cout<<"s7hw --check <schema.json>\ns7hw --run <schema.json> --frames <n> [--provider-library <path>]...\n"
                    <<"--replay-audio <capture.json> binds a single F32 AudioSource for --run or --check without devices.\n"
                    <<"--audio-input <backend> <device> binds a single F32 AudioSource for --check or explicit --run.\n"
                    <<"--record-audio <new-file.json> saves the finite F32 capture transfers during --run.\n"
#if defined(S7_WITH_SDR)
                    <<"--iq-input <backend> <device>, --replay-iq <file> and --record-iq <new-file> select C32 SDR receive capture.\n"
#endif
                    <<"s7hw --devices <backend> [--provider-library <path>]...\n"
                    <<"--run explicitly activates capture/playback"
#if defined(S7_WITH_SDR)
                    <<"/RF TX"
#endif
                    <<". Capture can drive a lower-rate AudioSink through Resamplers.\n"
#if defined(S7_WITH_SDR)
                    <<"--keep-sdr-active leaves PlutoSDR RF active after --run.\n"
#endif
                    <<"Same-rate audio monitoring requires one duplex session and drains on success. Other runs abort on completion.\nPlayback counts report accepted frames.\n"; return 0;
            } else if (arg=="--check" || arg=="--run" || arg=="--devices") {
                if (!mode.empty()) throw std::invalid_argument("choose one mode");
                mode=arg;
                if (arg=="--devices") backend=value(); else file=value();
            } else if (arg=="--frames") frames=positive(value());
#if defined(S7_WITH_SDR)
            else if (arg=="--keep-sdr-active") keep_sdr_active=true;
#endif
            else if (arg=="--audio-input" || arg=="--record-audio" || arg=="--replay-audio"
#if defined(S7_WITH_SDR)
                     || arg=="--iq-input" || arg=="--record-iq" || arg=="--replay-iq"
#endif
            ) {
                select_profile(arg.find("audio") != std::string::npos ? s7::hardware::audio_capture : s7::hardware::iq_capture);
                if (arg.starts_with("--record-")) destination=value();
                else if (arg.starts_with("--replay-")) recording=value();
                else {
                    auto name = value();
                    capture_input.emplace(std::move(name), value());
                }
            }
            else if (arg=="--provider-library") paths.emplace_back(value());
            else throw std::invalid_argument("unknown argument: "+arg);
        }
        if (mode.empty() || (mode=="--run" && !frames) || (mode!="--run" && frames)) throw std::invalid_argument("see s7hw --help");
#if defined(S7_WITH_SDR)
        if (keep_sdr_active && mode!="--run") throw std::invalid_argument("--keep-sdr-active requires --run");
#endif
        if (recording && (recording->empty() || mode=="--devices" || !paths.empty()))
            throw std::invalid_argument("replay requires a recording and excludes device discovery and provider modules");
        if (capture_input && (recording || mode=="--devices"))
            throw std::invalid_argument("device binding and file replay select distinct capture modes");
        if (destination && (mode!="--run" || destination->empty() || std::filesystem::exists(*destination)))
            throw std::invalid_argument("recording requires --run and a new recording path");
        auto& registry=s7::ElementRegistry::instance();
        s7::register_builtin_elements(registry); s7::audio::register_elements(registry);
        s7::register_io_elements(registry);
#if defined(S7_WITH_SDR)
        s7::sdr::register_elements(registry);
        s7::radio::register_elements(registry);
#endif
        std::optional<s7::ExecutableGraph> graph;
        std::uint64_t steps=frames;
        if (mode!="--devices") {
            std::ifstream input(file,std::ios::binary); if (!input) throw std::invalid_argument("cannot read schema: "+file);
            std::string json(4*1024*1024+1,'\0');
            input.read(json.data(),static_cast<std::streamsize>(json.size()));
            const auto size=static_cast<std::size_t>(input.gcount());
            if (input.bad()) throw std::runtime_error("schema read failed");
            if (size>4*1024*1024) throw std::invalid_argument("hardware schema exceeds 4 MiB");
            json.resize(size);
            boost::json::value payload = s7::schema_document_payload(s7::parse_json(json).as_object());
            if (recording) bind_capture_input(payload, profile->boundary, profile->replay_backend, *recording);
            if (capture_input) bind_capture_input(payload, profile->boundary, capture_input->first, capture_input->second);
            auto schema = s7::SchemaLibraryLoader::build_schema(payload, registry);
            graph=s7::Compiler::compile(schema);
            if (profile) {
                const auto boundaries = std::ranges::count_if(graph->elements, [](const auto& entry) {
                    return dynamic_cast<s7::hardware::Boundary*>(entry.second.get()) ||
                           dynamic_cast<s7::hardware::CaptureBlockSource*>(entry.second.get());
                });
                if (boundaries != 1)
                    throw std::invalid_argument(std::string("capture/replay permits only a single ")+std::string(s7::signal_type_info(profile->type).name)+" capture boundary");
            }
            const auto config=s7::hardware::graph_profile(*graph);
            if (schema.rate() && *schema.rate() != config.graph_rate)
                throw std::invalid_argument("Set the model step rate to " + config.graph_rate.to_string() + " for this hardware run.");
            if (profile) {
                if (config.boundary_type != profile->boundary || config.request.type != profile->type)
                    throw std::invalid_argument(std::string("capture/replay permits only a single ")+std::string(s7::signal_type_info(profile->type).name)+" capture boundary");
                if (recording && mode=="--check") s7::hardware::replay_provider(*profile)->prepare(config.request);
            }
            if (frames % config.frames_per_step)
                throw std::invalid_argument("--frames must be a whole number of capture blocks");
            steps=frames/config.frames_per_step;
#if defined(S7_WITH_SDR)
            if (keep_sdr_active && (config.request.backend != "soapy" ||
                                   !s7::sdr::can_keep_sdr_active(config.request.device)))
                throw std::invalid_argument("--keep-sdr-active requires PlutoSDR with libiio support");
#endif
            if (mode=="--check") {
                s7::hardware::Run checked(std::move(*graph));
                std::cout<<"Graph and hardware execution profile valid; no hardware activated.\n";
                return 0;
            }
        }
        s7::hardware::ProviderModules modules(recording ? paths : s7::hardware::provider_library_paths(std::move(paths)));
        auto resolve=[&](std::string_view name)->std::unique_ptr<s7::hardware::Provider> {
            if (recording) return s7::hardware::replay_provider(*profile);
            for (const auto& b:s7::audio::backends()) if (b==name) return s7::audio::provider(name);
#if defined(S7_WITH_SDR)
            for (const auto& b:s7::sdr::backends()) if (b==name) return s7::sdr::provider(name, keep_sdr_active);
#endif
            if (auto provider = modules.create(name)) return provider;
            throw std::invalid_argument("hardware backend unavailable: "+std::string(name));
        };
        if (mode=="--devices") {
            auto p=resolve(backend);
            for (const auto& d:p->devices())
                std::cout<<one_field(d.backend)<<"\t"<<one_field(d.selector)<<"\t"<<one_field(d.label)<<"\t"
                         <<one_field(d.identity_provenance)<<'\n';
            return 0;
        }
        s7::hardware::CaptureRecording captured;
        s7::hardware::Run run(std::move(*graph), [&](std::string_view name) {
            auto source = resolve(name);
            if (destination) return s7::hardware::record_capture_provider(std::move(source), captured);
            return source;
        });
        const auto& d=run.descriptor();
        std::cout<<"prepared backend="<<d.actual.backend<<" device="<<d.actual.device<<" rate="<<d.actual.rate.to_string()
            <<" session="<<d.session_id<<" format="<<s7::signal_type_info(d.actual.type).name<<'\n';
        if (recording) std::cout<<"recorded_segment="<<d.segment<<" recorded_clock="
                               <<(d.clock_id.empty() ? "unknown" : d.clock_id)<<'\n';
        for (const auto& [key,value]:d.backend_details) {
            // Requested and realized settings (ADR-028); native-format evidence too.
            if (key.starts_with("channel.") || key == "startup_silence_frames" || key == "reported_input_latency_s" ||
                key == "reported_output_latency_s" || key == "selected_device_name") std::cout<<key<<'='<<value<<'\n';
        }
        std::cout<<"start_interruptible="<<support_name(d.start_interruptible)<<'\n';
        std::cout<<std::flush;
        std::signal(SIGINT,[](int){interrupts.fetch_add(1,std::memory_order_relaxed);});
        std::signal(SIGTERM,[](int){interrupts.fetch_add(1,std::memory_order_relaxed);});
        std::stop_source stop;
        std::mutex returned_mutex;
        bool returned=false;
        std::jthread controller([&](std::stop_token st) {
            std::optional<std::chrono::steady_clock::time_point> give_up;
            while (!st.stop_requested()) {
                const auto signals=interrupts.load(std::memory_order_relaxed);
                if (signals && !give_up) {
                    give_up=std::chrono::steady_clock::now()+cancel_grace;
                    stop.request_stop();
                }
                if (give_up && (signals>1 || std::chrono::steady_clock::now()>=*give_up)) {
                    std::lock_guard lock(returned_mutex);
                    if (returned) break;
                    std::cout<<"status=cancelled backend_returned=false"<<std::endl;
                    std::cerr<<"s7hw: the backend did not return after cancellation; exiting without releasing it\n";
                    std::_Exit(2);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        s7::hardware::RunDeadlines timing;
        const auto mark_returned=[&] { std::lock_guard lock(returned_mutex); returned=true; };
        s7::hardware::RunStats result;
        try { result=run.execute(steps,std::chrono::milliseconds(1000),timing,stop.get_token()); }
        catch (...) { mark_returned(); throw; }
        mark_returned();
        controller.request_stop();
        if (destination) captured.save(*destination, result);
        std::cout<<"status="<<s7::hardware::to_string(result.status)<<" "<<result.frame_counts()
                 <<" native_error="<<result.native_error<<'\n';
        const auto report = [](const char* operation, const s7::hardware::DeadlineStats& t) {
            std::cout << "operation=" << operation << " calls=" << t.calls
                      << " timeouts=" << t.timeouts << " late_returns=" << t.late_returns
                      << " max_lateness_ns=" << t.maximum_lateness.count() << '\n';
        };
        report("start", timing.start);
        report("capture", timing.capture);
        report("playback", timing.playback);
        report("drain", timing.drain);
        return result.status==s7::hardware::Status::Ok?0:2;
    } catch (const std::exception& e) { std::cerr<<"s7hw: "<<e.what()<<'\n'; return 1; }
}
