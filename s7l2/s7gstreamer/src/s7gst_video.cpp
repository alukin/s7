// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
//
// GS-V1/GS-V2 whole-frame host. Runs the saved S7 model one frame per graph
// step: a GStreamer source feeds the model's PackedFrameSource, and the
// model's Gray8 output goes to a GStreamer sink fragment.
#include "packed_capture.hpp"
#include "video_bridge.hpp"

#include <s7/array_port.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/compiler.hpp>
#include <s7/json_parse.hpp>
#include <s7/plugin_loader.hpp>
#include <s7/runtime.hpp>
#include <s7/schema_library.hpp>

#include <algorithm>
#include <charconv>
#include <csignal>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
using Clock = std::chrono::steady_clock;

std::atomic<bool> cancel_requested{false};
extern "C" void request_cancel(int) { cancel_requested.store(true); }

std::uint64_t positive(std::string_view text, const char* option) {
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || !value)
        throw std::invalid_argument(std::string(option) + " requires a positive integer");
    return value;
}

boost::json::value read_json(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::invalid_argument("Cannot read diagram: " + path.string());
    constexpr std::size_t limit = 4 * 1024 * 1024;
    std::string text(limit + 1, '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (input.bad() || input.gcount() > static_cast<std::streamsize>(limit)) throw std::invalid_argument("Diagram exceeds 4 MiB");
    text.resize(static_cast<std::size_t>(input.gcount()));
    return s7::parse_json(text);
}

const boost::json::object& element_params(const boost::json::object& schema, std::string_view id, std::string_view type) {
    for (const auto& value : schema.at("elements").as_array()) {
        const auto& element = value.as_object();
        if (element.at("id").as_string() != id) continue;
        if (element.at("type").as_string() != type)
            throw std::invalid_argument("Element " + std::string(id) + " must be a " + std::string(type));
        return element.at("params").as_object();
    }
    throw std::invalid_argument("Diagram has no element " + std::string(id));
}

// Nearest-rank percentiles of frame ages, in milliseconds.
std::string age_summary(const char* name, std::vector<std::int64_t> ages) {
    if (ages.empty()) return std::string(name) + "_frames=0";
    std::ranges::sort(ages);
    auto at = [&](double q) {
        const auto rank = static_cast<std::size_t>(std::ceil(q * static_cast<double>(ages.size())));
        return static_cast<double>(ages[std::clamp<std::size_t>(rank, 1, ages.size()) - 1]) / 1e6;
    };
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << name << "_frames=" << ages.size() << ' ' << name
        << "_ms_min=" << static_cast<double>(ages.front()) / 1e6 << ' ' << name << "_ms_p50=" << at(0.5) << ' '
        << name << "_ms_p95=" << at(0.95) << ' ' << name << "_ms_max=" << static_cast<double>(ages.back()) / 1e6;
    return out.str();
}

void usage(std::ostream& out) {
    out << "s7gst-video --plugin <video-elements> --diagram <file> --source <id> --output <id>\n"
           "            --input <gst source fragment> --sink <gst sink fragment> (--frames <n> | --check)\n"
           "            [--stream-id <n>] [--timeout-ms <n>] [--allow-conversion] [--record-input <manifest.json>]\n"
           "Runs the saved model one whole frame per step. The input fragment must deliver\n"
           "the PackedFrameSource geometry, format and frame rate exactly; the output fragment\n"
           "receives GRAY8 frames from the output element. --check builds both pipelines without\n"
           "changing their state, so no camera or display is opened. Only the named element\n"
           "factories are accepted; converters require --allow-conversion and are reported.\n"
           "--record-input saves input frames and timing for packed replay after a successful run.\n"
           "For a live source, frame ages are reported: capture PTS to S7 admission (latency_admit)\n"
           "and to handoff of the S7 output frame to the output pipeline (latency_output). They\n"
           "exclude display and sensor exposure. Each pipeline must start within --timeout-ms.\n"
           "SIGINT or SIGTERM cancels within about 20 ms of a wait: both pipelines stop, whole\n"
           "frames already written stay, exit 130. A pipeline that does not stop within 0.5 s\n"
           "(an element blocked in a read or write) is left behind as the process exits.\n";
}
} // namespace

int main(int argc, char** argv) try {
    std::string plugin, diagram, source, output, input_fragment, sink_fragment, recording_manifest;
    std::uint64_t frames = 0, stream_id = 1, timeout_ms = 1000;
    bool check = false, allow_conversion = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc) throw std::invalid_argument("missing value for " + arg);
            return argv[i];
        };
        if (arg == "--help") { usage(std::cout); return 0; }
        else if (arg == "--plugin") plugin = value();
        else if (arg == "--diagram") diagram = value();
        else if (arg == "--source") source = value();
        else if (arg == "--output") output = value();
        else if (arg == "--input") input_fragment = value();
        else if (arg == "--sink") sink_fragment = value();
        else if (arg == "--record-input") {
            recording_manifest = value();
            if (recording_manifest.empty()) throw std::invalid_argument("--record-input requires a manifest file path");
        }
        else if (arg == "--frames") frames = positive(value(), "--frames");
        else if (arg == "--stream-id") stream_id = positive(value(), "--stream-id");
        else if (arg == "--timeout-ms") timeout_ms = positive(value(), "--timeout-ms");
        else if (arg == "--check") check = true;
        else if (arg == "--allow-conversion") allow_conversion = true;
        else throw std::invalid_argument("unknown argument: " + arg);
    }
    if (plugin.empty() || diagram.empty() || source.empty() || output.empty() || input_fragment.empty() ||
        sink_fragment.empty() || check == (frames != 0) || (check && !recording_manifest.empty())) {
        usage(std::cerr);
        return 2;
    }

    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::PluginLoader loader;
    if (!loader.load_plugin(plugin, registry)) throw std::runtime_error("Cannot load the video element plugin: " + plugin);
    const auto schema_json = s7::schema_document_payload(read_json(diagram).as_object());
    const auto& params = element_params(schema_json, source, "PackedFrameSource");
    const s7video::PackedLayout layout{s7video::packed_format(params.at("format").as_string()),
                                       params.at("width").to_number<std::int64_t>(),
                                       params.at("height").to_number<std::int64_t>(),
                                       params.at("stride").to_number<std::int64_t>()};
    const auto rate = s7::Rate::from_hz(params.at("frame_rate").to_number<double>());

    const auto schema = s7::SchemaLibraryLoader::build_schema(schema_json);
    auto graph = s7::Compiler::compile(schema);
    auto* binding = dynamic_cast<s7video::PackedFrameBinding*>(graph.elements.at(source).get());
    if (!binding) throw std::invalid_argument("Source element does not accept a host-bound frame reader");
    s7::NodeRuntime runtime(std::move(graph));
    if (runtime.graph_rate() != rate) throw std::invalid_argument("GStreamer video requires one graph rate matching the frame rate.");
    runtime.set_model_time_rate(schema.rate().value_or(rate));
    const auto checked_frames = check ? 1 : frames;
    auto reader = std::make_unique<s7gst::GstPackedFrameReader>(
        s7gst::parse_fragment(input_fragment, s7gst::Media::Video, s7gst::Role::Source, allow_conversion), layout, rate,
        s7gst::GstPackedFrameReader::Options{stream_id, checked_frames, std::chrono::milliseconds(timeout_ms),
                                             &cancel_requested});
    auto* bridge = reader.get();
    s7gst::PackedCaptureReader* capture = nullptr;
    if (!recording_manifest.empty()) {
        auto recorder = std::make_unique<s7gst::PackedCaptureReader>(std::move(reader), recording_manifest, frames);
        capture = recorder.get();
        binding->bind(std::move(recorder));
    } else {
        binding->bind(std::move(reader));
    }
    const auto* descriptor = runtime.array_output_descriptor(output, 0);
    if (!descriptor || descriptor->rank() != 2 || descriptor->type() != s7::SignalType::U8)
        throw std::invalid_argument("Output element port 0 must be a rank-two U8 image");
    const auto height = static_cast<std::int64_t>(descriptor->extents()[0]);
    const auto width = static_cast<std::int64_t>(descriptor->extents()[1]);
    s7gst::GstGrayFrameWriter writer(
        s7gst::parse_fragment(sink_fragment, s7gst::Media::Video, s7gst::Role::Sink, allow_conversion), width, height,
        rate, 2);
    std::cout << "gstreamer_version=" << s7gst::runtime_version() << "\nmodel_layout=" << std::string_view(params.at("format").as_string())
              << ' ' << layout.width << 'x' << layout.height << " stride=" << layout.stride << " rate=" << rate.to_string()
              << "\noutput_caps=" << writer.caps() << " output_stride=" << writer.row_stride() << '\n';
    if (check) {
        std::cout << "Diagram and GStreamer pipelines valid; no media activated.\n";
        return 0;
    }

    const auto timeout = std::chrono::milliseconds(timeout_ms);
    std::signal(SIGINT, request_cancel);
    std::signal(SIGTERM, request_cancel);
    s7::ArrayPool::Retention retention;
    std::vector<std::int64_t> output_ages;
    try {
        writer.start(Clock::now() + timeout, &cancel_requested);
        bridge->start(Clock::now() + timeout);
        for (std::uint64_t frame = 0; frame < frames; ++frame) {
            runtime.step();
            if (frame == 0 && !runtime.admit_array_output(output, 0, retention, 1, descriptor->byte_size()))
                throw std::runtime_error("Cannot retain frames on the output element");
            const auto sample = runtime.try_retain_array_output(output, 0, retention);
            if (!sample || sample->domain_step != runtime.step_count())
                throw std::runtime_error("Graph step did not commit a new output frame");
            if (!sample->value.image || sample->value.image->pixel_format != s7::ImagePixelFormat::Gray8)
                throw std::runtime_error("Output frame has no Gray8 image metadata");
            writer.write(sample->value.lease.values<s7::SignalType::U8>(), sample->value.origin,
                         sample->value.media_timing, Clock::now() + timeout, &cancel_requested);
            // Age of the captured frame when its S7 output reaches the output pipeline.
            const auto& timing = sample->value.media_timing;
            if (bridge->stats().live && timing && timing->presentation_time && timing->presentation_time->ticks >= 0)
                if (const auto now = bridge->running_time()) {
                    const auto& pts = *timing->presentation_time;
                    const auto ns = gst_util_uint64_scale(static_cast<guint64>(pts.ticks),
                                                          GST_SECOND * pts.ticks_per_second.denominator,
                                                          pts.ticks_per_second.numerator);
                    output_ages.push_back(static_cast<std::int64_t>(*now) - static_cast<std::int64_t>(ns));
                }
        }
        writer.finish(Clock::now() + timeout);
    } catch (const s7gst::Cancelled&) {
        bridge->stop();
        writer.stop();
        std::cerr << "frames_admitted=" << bridge->stats().frames << " graph_steps=" << runtime.step_count()
                  << "\nstatus=cancelled\n";
        return 130;
    } catch (...) {
        bridge->stop();
        writer.stop();
        std::cerr << "frames_admitted=" << bridge->stats().frames << " graph_steps=" << runtime.step_count() << '\n';
        throw;
    }
    bridge->stop();
    const auto& stats = bridge->stats();
    if (capture) {
        capture->finish(stats);
        std::cout << "recorded_input=" << recording_manifest << '\n';
    }
    std::cout << "input_caps=" << stats.caps << "\ninput_stride=" << stats.row_stride << " plane_offset=" << stats.plane_offset
              << "\nframes_admitted=" << stats.frames << " graph_steps=" << runtime.step_count()
              << " frames_delivered=" << frames << " discontinuities=" << stats.discontinuities
              << "\nsequence_first=" << stats.first_sequence << " sequence_last=" << stats.last_sequence
              << " sequence_gaps_frames=" << (stats.last_sequence - stats.first_sequence + 1 - stats.frames) << "\npts_first_ns="
              << (stats.first_pts ? std::to_string(*stats.first_pts) : "none")
              << " pts_last_ns=" << (stats.last_pts ? std::to_string(*stats.last_pts) : "none")
              << " pts_domain=gstreamer-buffer-pts\n";
    if (stats.live) {
        std::cout << "source_live=true reported_latency_ms="
                  << (stats.reported_latency ? std::to_string(static_cast<double>(*stats.reported_latency) / 1e6) : "none")
                  << '\n' << age_summary("latency_admit", stats.admit_age_ns) << '\n'
                  << age_summary("latency_output", output_ages) << '\n';
    } else {
        std::cout << "source_live=false latency=not-measured\n";
    }
    std::cout << "status=ok\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "s7gst-video: " << error.what() << '\n';
    return 1;
}
