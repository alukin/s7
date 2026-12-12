// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Production native PipeWire duplex session against a fake PipeWire C API and
// a fake registry. No libpipewire, server or audio device is involved.
#include "../src/pipewire_duplex.hpp"
#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/node/io.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/profiler.h>
#include <spa/pod/builder.h>
#include <functional>
#include <algorithm>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <iostream>
#include <map>
#include <span>
#include <string>
#include <vector>

using namespace s7::hardware;
namespace detail = s7::audio::detail;

namespace {
constexpr std::uint32_t Duration = 2;
struct FakeStream {
    const pw_stream_events* events{};
    void* user{};
    bool capture{}, active{}, flushed{};
    float samples[16]{};
    spa_chunk chunk{};
    spa_data data{};
    spa_meta_header header{};
    spa_meta meta{};
    spa_buffer spa{};
    pw_buffer buffer{};
    spa_io_position position{};
    std::map<std::string, std::string> properties;
    FakeStream() {
        data.data = samples;
        data.maxsize = sizeof(samples);
        data.chunk = &chunk;
        spa.n_datas = 1;
        spa.datas = &data;
        meta.type = SPA_META_Header;
        meta.size = sizeof(header);
        meta.data = &header;
        spa.n_metas = 1;
        spa.metas = &meta;
        buffer.buffer = &spa;
        position.clock.id = 7;
        position.clock.rate = SPA_FRACTION(1, 48000);
        position.clock.duration = Duration;
    }
    void process() { events->process(user); }
};
int loops = 0, streams = 0, connections = 0;
bool stall_playback = false; // The playback stream never reaches PAUSED.
// The fake server profiler: the session's callback, and whether it binds.
std::function<void(const spa_pod*)> profile_callback;
int subscriptions = 0;
// A profiler event with one driver cycle at position; blocks are (node id,
// xrun count), the first the driver; a negative count omits the field.
std::vector<std::uint8_t> profile_event(std::uint64_t position, std::vector<std::pair<std::uint32_t, int>> blocks) {
    std::vector<std::uint8_t> bytes(4096);
    spa_pod_builder b;
    spa_pod_builder_init(&b, bytes.data(), static_cast<std::uint32_t>(bytes.size()));
    spa_pod_frame f[2];
    spa_fraction rate{1, 48000};
    spa_pod_builder_push_struct(&b, &f[0]);
    spa_pod_builder_push_object(&b, &f[1], SPA_TYPE_OBJECT_Profiler, 0);
    spa_pod_builder_prop(&b, SPA_PROFILER_clock, 0);
    spa_pod_builder_add_struct(&b, SPA_POD_Int(0), SPA_POD_Int(7), SPA_POD_String("api.alsa.2"), SPA_POD_Long(0),
                               SPA_POD_Fraction(&rate), SPA_POD_Long(static_cast<std::int64_t>(position)),
                               SPA_POD_Long(Duration), SPA_POD_Long(0), SPA_POD_Double(1.0), SPA_POD_Long(0),
                               SPA_POD_Int(0), SPA_POD_Int(0), SPA_POD_Long(0));
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const auto [id, xruns] = blocks[i];
        spa_pod_builder_prop(&b, i ? SPA_PROFILER_followerBlock : SPA_PROFILER_driverBlock, 0);
        if (xruns >= 0)
            spa_pod_builder_add_struct(&b, SPA_POD_Int(static_cast<std::int32_t>(id)), SPA_POD_String("n"), SPA_POD_Long(0),
                                       SPA_POD_Long(0), SPA_POD_Long(0), SPA_POD_Long(0), SPA_POD_Int(0),
                                       SPA_POD_Fraction(&rate), SPA_POD_Int(xruns));
        else
            spa_pod_builder_add_struct(&b, SPA_POD_Int(static_cast<std::int32_t>(id)), SPA_POD_String("n"), SPA_POD_Long(0),
                                       SPA_POD_Long(0), SPA_POD_Long(0), SPA_POD_Long(0), SPA_POD_Int(0),
                                       SPA_POD_Fraction(&rate));
    }
    spa_pod_builder_pop(&b, &f[1]);
    spa_pod_builder_pop(&b, &f[0]);
    assert(b.state.offset <= bytes.size());
    return bytes;
}
void profile(std::uint64_t position, std::vector<std::pair<std::uint32_t, int>> blocks) {
    const auto event = profile_event(position, std::move(blocks));
    profile_callback(reinterpret_cast<const spa_pod*>(event.data()));
}
FakeStream *capture_stream{}, *playback_stream{};
std::map<std::string, std::string> pending_properties;
std::vector<detail::RegistryObject> registry;
std::vector<std::string> clocks{"api.alsa.2", "api.alsa.2"};

detail::RegistryObject device(std::uint32_t id, std::string name) { return {id, true, std::move(name), "9" + std::to_string(id), "Audio/Device", ""}; }
detail::RegistryObject node(std::uint32_t id, std::string name, std::string media, std::uint32_t device) {
    return {id, false, std::move(name), "9" + std::to_string(id), std::move(media), std::to_string(device)};
}
Request request(Direction d) {
    Request r;
    r.backend = "pipewire";
    r.device = "card";
    r.direction = d;
    r.channels = {"0", "1"};
    r.block_frames = 2;
    r.queue_frames = 4;
    return r;
}
template <class F> void rejects(F f) {
    bool bad = false;
    try { f(); } catch (const std::exception&) { bad = true; }
    assert(bad);
}
const auto soon = [] { return std::chrono::steady_clock::now() + std::chrono::milliseconds(200); };

struct Pair {
    DuplexStreams streams;
    std::shared_ptr<detail::PipeWireDuplex> session;
};
Pair prepare(std::uint64_t frames) {
    std::weak_ptr<detail::PipeWireDuplex> slot;
    Pair p{detail::prepare_pipewire_duplex(request(Direction::Capture), request(Direction::Playback), slot), {}};
    p.session = slot.lock();
    assert(p.session && capture_stream && playback_stream);
    for (auto* s : {capture_stream, playback_stream})
        s->events->io_changed(s->user, SPA_IO_Position, &s->position, sizeof(s->position));
    p.session->limit(frames);
    assert(p.streams.playback->start(Deadline::max()) == Status::Ok);
    assert(!capture_stream->active && !playback_stream->active);
    assert(p.streams.capture->start(Deadline::max()) == Status::Ok);
    assert(capture_stream->active && playback_stream->active);
    return p;
}
// One graph cycle at position: capture frames [first, first+Duration) arrive.
void capture_cycle(std::uint64_t position, float first) {
    auto& s = *capture_stream;
    s.position.clock.position = position;
    s.header.flags = 0;
    s.chunk = {};
    s.chunk.size = Duration * 8;
    s.chunk.stride = 8;
    for (std::uint32_t i = 0; i < Duration * 2; ++i) s.samples[i] = first + static_cast<float>(i / 2);
    s.process();
}
void playback_cycle(std::uint64_t position) {
    auto& s = *playback_stream;
    s.position.clock.position = position;
    s.buffer.requested = Duration;
    std::fill(std::begin(s.samples), std::end(s.samples), -1.0f);
    s.process();
}
// The S7 owner: move what was captured to playback.
void relay(const Pair& p, std::size_t frames) {
    float block[4]{};
    const auto read = p.streams.capture->read(std::as_writable_bytes(std::span(block)), frames, soon());
    assert(read.status == Status::Ok && read.frames == frames);
    assert(p.streams.playback->write(std::as_bytes(std::span(block)), frames, soon()).frames == frames);
}
Transfer read_fault(const Pair& p) {
    float block[4]{};
    return p.streams.capture->read(std::as_writable_bytes(std::span(block)), 2, soon());
}
} // namespace

namespace s7::audio {
void initialize_pipewire() {}
namespace detail {
std::unique_ptr<ProfilerSubscription> subscribe_profiler(pw_context*, pw_core*, std::function<void(const spa_pod*)> on_profile,
                                                         std::function<void()> on_bound) {
    struct Bound final : ProfilerSubscription {
        ~Bound() override { --subscriptions; profile_callback = nullptr; }
        bool bound() const noexcept override { return true; }
    };
    ++subscriptions;
    profile_callback = std::move(on_profile);
    on_bound();
    return std::make_unique<Bound>();
}
} // namespace detail
namespace detail {
std::vector<RegistryObject> pipewire_registry_snapshot() { return registry; }
std::vector<std::string> pipewire_clock_names(const std::vector<std::uint32_t>& nodes) {
    assert(nodes.size() == 2 && nodes[0] == 11 && nodes[1] == 12);
    return clocks;
}
} // namespace detail
} // namespace s7::audio

extern "C" {
void pw_init(int*, char***) {}
pw_thread_loop* pw_thread_loop_new(const char*, const spa_dict*) { ++loops; return reinterpret_cast<pw_thread_loop*>(new int); }
void pw_thread_loop_destroy(pw_thread_loop* p) { delete reinterpret_cast<int*>(p); --loops; }
pw_loop* pw_thread_loop_get_loop(pw_thread_loop* p) { return reinterpret_cast<pw_loop*>(p); }
int pw_thread_loop_start(pw_thread_loop*) { return 0; }
void pw_thread_loop_stop(pw_thread_loop*) {}
void pw_thread_loop_lock(pw_thread_loop*) {}
void pw_thread_loop_unlock(pw_thread_loop*) {}
void pw_thread_loop_signal(pw_thread_loop*, bool) {}
int pw_thread_loop_get_time(pw_thread_loop*, timespec*, int64_t) { return 0; }
int pw_thread_loop_timed_wait_full(pw_thread_loop*, const timespec*) { return -ETIMEDOUT; }
pw_context* pw_context_new(pw_loop*, pw_properties* props, size_t) { assert(!props); return reinterpret_cast<pw_context*>(new int); }
void pw_context_destroy(pw_context* c) { delete reinterpret_cast<int*>(c); }
pw_core* pw_context_connect(pw_context*, pw_properties*, size_t) { ++connections; return reinterpret_cast<pw_core*>(new int); }
int pw_core_disconnect(pw_core* c) { delete reinterpret_cast<int*>(c); --connections; return 0; }
pw_properties* pw_properties_new(const char* key, ...) {
    pending_properties.clear();
    va_list args;
    va_start(args, key);
    for (const char* k = key; k; k = va_arg(args, const char*)) pending_properties[k] = va_arg(args, const char*);
    va_end(args);
    return reinterpret_cast<pw_properties*>(new int);
}
int pw_properties_set(pw_properties*, const char* key, const char* value) { pending_properties[key] = value; return 0; }
pw_stream* pw_stream_new(pw_core*, const char*, pw_properties* props) {
    delete reinterpret_cast<int*>(props);
    auto* s = new FakeStream;
    s->properties = pending_properties;
    ++streams;
    return reinterpret_cast<pw_stream*>(s);
}
void pw_stream_add_listener(pw_stream* p, spa_hook*, const pw_stream_events* events, void* user) {
    auto* s = reinterpret_cast<FakeStream*>(p);
    s->events = events;
    s->user = user;
}
int pw_stream_connect(pw_stream* p, pw_direction direction, uint32_t, pw_stream_flags flags, const spa_pod**, uint32_t) {
    assert((flags & PW_STREAM_FLAG_INACTIVE) && (flags & PW_STREAM_FLAG_RT_PROCESS));
    auto* s = reinterpret_cast<FakeStream*>(p);
    s->capture = direction == PW_DIRECTION_INPUT;
    (s->capture ? capture_stream : playback_stream) = s;
    if (stall_playback && !s->capture) return 0;
    s->events->state_changed(s->user, PW_STREAM_STATE_CONNECTING, PW_STREAM_STATE_PAUSED, nullptr);
    std::uint8_t bytes[1024];
    auto builder = SPA_POD_BUILDER_INIT(bytes, sizeof(bytes));
    spa_audio_info_raw raw{};
    raw.format = SPA_AUDIO_FORMAT_F32;
    raw.channels = 2;
    raw.rate = 48000;
    s->events->param_changed(s->user, SPA_PARAM_Format, spa_format_audio_raw_build(&builder, SPA_PARAM_Format, &raw));
    return 0;
}
void pw_stream_destroy(pw_stream* p) {
    auto* s = reinterpret_cast<FakeStream*>(p);
    if (s == capture_stream) capture_stream = nullptr;
    if (s == playback_stream) playback_stream = nullptr;
    delete s;
    --streams;
}
int pw_stream_set_active(pw_stream* p, bool active) { reinterpret_cast<FakeStream*>(p)->active = active; return 0; }
uint32_t pw_stream_get_node_id(pw_stream* p) { return reinterpret_cast<FakeStream*>(p)->capture ? 31 : 32; }
pw_buffer* pw_stream_dequeue_buffer(pw_stream* p) { return &reinterpret_cast<FakeStream*>(p)->buffer; }
int pw_stream_queue_buffer(pw_stream*, pw_buffer*) { return 0; }
int pw_stream_flush(pw_stream* p, bool drain) { assert(drain); reinterpret_cast<FakeStream*>(p)->flushed = true; return 0; }
}

int main() {
    // Target selection: a device, or one of its nodes, names one node pair.
    registry = {device(10, "alsa_card.x"), node(11, "in", "Audio/Source", 10), node(12, "out", "Audio/Sink", 10),
                device(20, "alsa_card.y"), node(21, "y-in", "Audio/Source", 20)};
    for (const auto* selector : {"alsa_card.x", "10", "910", "in", "out", "911"}) {
        const auto t = detail::select_duplex_targets(registry, selector);
        assert(t.device_id == "10" && t.capture_node == "in" && t.playback_node == "out");
        assert(t.capture_id == 11 && t.playback_id == 12);
    }
    rejects([] { detail::select_duplex_targets(registry, "missing"); });
    rejects([] { detail::select_duplex_targets(registry, "alsa_card.y"); }); // No playback node.
    {
        auto twice = registry;
        twice.push_back(node(13, "in2", "Audio/Source", 10));
        rejects([&] { detail::select_duplex_targets(twice, "alsa_card.x"); });
    }
    detail::require_shared_clock("api.alsa.2", "api.alsa.2");
    rejects([] { detail::require_shared_clock("api.alsa.c-2", "api.alsa.p-2"); });
    rejects([] { detail::require_shared_clock("", ""); });

    registry = {device(10, "card"), node(11, "in", "Audio/Source", 10), node(12, "out", "Audio/Sink", 10)};
    {
        // Request validation happens before any PipeWire object exists.
        std::weak_ptr<detail::PipeWireDuplex> slot;
        auto in = request(Direction::Capture);
        auto out = request(Direction::Playback);
        out.device = "other";
        rejects([&] { detail::prepare_pipewire_duplex(in, out, slot); });
        out = request(Direction::Playback);
        out.options = {{"underrun", "rebuffer"}};
        rejects([&] { detail::prepare_pipewire_duplex(in, out, slot); });
        out = request(Direction::Playback);
        out.queue_frames = out.block_frames = 1;
        rejects([&] { detail::prepare_pipewire_duplex(in, out, slot); });
        clocks = {"api.alsa.c-2", "api.alsa.p-2"};
        rejects([&] { detail::prepare_pipewire_duplex(request(Direction::Capture), request(Direction::Playback), slot); });
        clocks = {"api.alsa.2", "api.alsa.2"};
        assert(loops == 0 && streams == 0 && connections == 0);
        // Preparation times out: everything opened so far is released.
        stall_playback = true;
        rejects([&] { detail::prepare_pipewire_duplex(request(Direction::Capture), request(Direction::Playback), slot); });
        stall_playback = false;
        assert(loops == 0 && streams == 0 && connections == 0 && slot.expired());
    }
    {
        // Happy path: queue_frames of silence from the first capture cycle,
        // then the relayed capture, exactly; flush on the final buffer.
        auto p = prepare(6);
        const auto& d = p.streams.capture->descriptor();
        assert(d.session_id == p.streams.playback->descriptor().session_id && d.clock_id.starts_with("pipewire:group:"));
        assert(d.clock_id == p.streams.playback->descriptor().clock_id);
        assert(d.backend_details.at("pipewire.clock_name") == "api.alsa.2" && d.backend_details.at("startup_silence_frames") == "4");
        assert(capture_stream->properties.at(PW_KEY_TARGET_OBJECT) == "in");
        assert(playback_stream->properties.at(PW_KEY_TARGET_OBJECT) == "out");
        assert(capture_stream->properties.at(PW_KEY_NODE_GROUP) == playback_stream->properties.at(PW_KEY_NODE_GROUP));
        std::vector<float> played;
        const auto take = [&] {
            for (std::uint32_t i = 0; i < Duration; ++i) played.push_back(playback_stream->samples[2 * i]);
        };
        playback_cycle(100); // Before capture starts: silence.
        take();
        for (std::uint64_t cycle = 0; cycle < 5; ++cycle) {
            const auto pos = 102 + cycle * Duration;
            capture_cycle(pos, static_cast<float>(1 + cycle * Duration)); // Frames 1, 2, ...
            playback_cycle(pos);
            take();
            if (cycle < 3) relay(p, Duration); // The owner relays after the cycle.
            assert(playback_stream->chunk.size == Duration * 8);
        }
        const std::vector<float> expected{0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6};
        assert(played == expected);
        assert(playback_stream->flushed && p.streams.playback->emergency_output_frames() == 0);
        assert(p.session->drain(std::chrono::steady_clock::now(), {}).status == Status::Timeout);
        playback_stream->events->drained(playback_stream->user);
        assert(p.session->drain(Deadline::max(), {}).status == Status::Ok);
    }
    assert(loops == 0 && streams == 0 && connections == 0);
    const auto expect_fault = [](Status status, int code, auto&& inject) {
        auto p = prepare(64);
        capture_cycle(100, 1);
        playback_cycle(100);
        inject();
        const auto fault = read_fault(p);
        if (fault.status == Status::Ok) { // The first, intact cycle.
            const auto next = read_fault(p);
            assert(next.status == status && next.native_error == code);
        } else {
            assert(fault.status == status && fault.native_error == code);
        }
        assert(p.session->drain(Deadline::max(), {}).status == status);
    };
    // A cycle the capture stream missed.
    expect_fault(Status::ContinuityLost, 1, [] { capture_cycle(104, 3); });
    // A cycle the playback stream missed.
    expect_fault(Status::ContinuityLost, 1, [] { playback_cycle(104); });
    // The driver's xrun recovery.
    expect_fault(Status::ContinuityLost, 2, [] {
        capture_stream->position.clock.flags = SPA_IO_CLOCK_FLAG_XRUN_RECOVER;
        capture_cycle(102, 3);
    });
    // A capture buffer shorter than the cycle.
    expect_fault(Status::ContinuityLost, 5, [] {
        capture_stream->position.clock.position = 102;
        capture_stream->chunk.size = 8;
        capture_stream->process();
    });
    // A capture buffer flagged discontinuous after the first.
    expect_fault(Status::ContinuityLost, 4, [] {
        capture_stream->position.clock.position = 102;
        capture_stream->header.flags = SPA_META_HEADER_FLAG_DISCONT;
        capture_stream->process();
    });
    // A playback request other than the cycle.
    expect_fault(Status::ContinuityLost, 7, [] {
        playback_stream->position.clock.position = 102;
        playback_stream->buffer.requested = 1;
        playback_stream->process();
    });
    // Playback follows another driver than capture.
    expect_fault(Status::InvalidConfiguration, 10, [] {
        playback_stream->position.clock.id = 8;
        playback_cycle(102);
    });
    // The graph runs at another rate.
    expect_fault(Status::InvalidConfiguration, 9, [] {
        capture_stream->position.clock.rate = SPA_FRACTION(1, 44100);
        capture_cycle(102, 3);
    });
    // The server or target goes away.
    expect_fault(Status::Disconnected, 0, [] {
        capture_stream->events->state_changed(capture_stream->user, PW_STREAM_STATE_STREAMING, PW_STREAM_STATE_UNCONNECTED, "gone");
    });
    {
        // Strict playback: the owner relays frames 1-2, then is late.
        auto p = prepare(64);
        capture_cycle(100, 1);
        relay(p, 2);
        playback_cycle(100); // Startup silence, positions 100-103.
        capture_cycle(102, 3);
        playback_cycle(102);
        capture_cycle(104, 5);
        playback_cycle(104); // Frames 1-2.
        assert(playback_stream->samples[0] == 1 && playback_stream->samples[2] == 2);
        playback_cycle(106); // Frames 3-4 were never relayed.
        assert(p.session->drain(Deadline::max(), {}).status == Status::Underflow);
    }
    assert(loops == 0 && streams == 0 && connections == 0);

    // Profiler events: one sample per Profiler object with a clock; counters
    // of blocks without the optional xrun field are not reported.
    {
        const auto event = profile_event(500, {{11, 3}, {12, 1}, {40, -1}});
        const auto samples = detail::parse_profile(reinterpret_cast<const spa_pod*>(event.data()));
        assert(samples.size() == 1 && samples[0].clock_id == 7 && samples[0].position == 500 && samples[0].duration == Duration);
        using X = std::vector<std::pair<std::uint32_t, std::uint32_t>>;
        assert((samples[0].xruns == X{{11, 3}, {12, 1}}));
        assert(detail::parse_profile(nullptr).empty());
    }
    {
        // Baseline from the first sample, rebase before capture, fault after.
        detail::XrunTracker tracker({11, 12});
        const auto sample = [](std::uint64_t position, std::vector<std::pair<std::uint32_t, std::uint32_t>> xruns) {
            return detail::ProfileSample{7, position, Duration, std::move(xruns)};
        };
        assert(!tracker.observe(sample(90, {{11, 5}, {12, 2}, {40, 9}}), 0, false));
        assert(!tracker.observe(sample(92, {{11, 6}}), 0, false));      // Before capture: new baseline.
        assert(!tracker.observe(sample(98, {{11, 7}}), 100, true));    // Cycle ends before capture start.
        assert(!tracker.observe(sample(100, {{11, 7}, {40, 10}}), 100, true)); // Unwatched node.
        assert(tracker.observed_end() == 102);
        assert(tracker.observe(sample(104, {{12, 3}}), 100, true));
    }
    registry.push_back({99, false, {}, {}, {}, {}, true});
    {
        // A server-side xrun of the playback device node stops the run.
        auto p = prepare(64);
        assert(subscriptions == 1);
        assert(p.streams.capture->descriptor().backend_details.at("pipewire.server_xrun_monitor").starts_with("profiler"));
        profile(98, {{11, 4}, {12, 9}, {31, 0}, {32, 0}});
        capture_cycle(100, 1);
        playback_cycle(100);
        profile(100, {{11, 4}, {12, 9}, {31, 0}, {32, 0}});
        assert(read_fault(p).status == Status::Ok);
        profile(102, {{11, 4}, {12, 10}, {31, 0}, {32, 0}});
        const auto fault = read_fault(p);
        assert(fault.status == Status::ContinuityLost && fault.native_error == 11);
    }
    assert(subscriptions == 0 && loops == 0 && streams == 0 && connections == 0);
    {
        // Drain waits until the profiler reported the cycle after the final
        // frames; an xrun there would otherwise go unseen.
        auto p = prepare(2);
        capture_cycle(100, 1);
        playback_cycle(100);
        relay(p, 2);
        for (std::uint64_t pos = 102; pos <= 106; pos += Duration) {
            capture_cycle(pos, 3);
            playback_cycle(pos);
        }
        assert(playback_stream->flushed); // Final frames at 104-105; flush in that cycle.
        playback_stream->events->drained(playback_stream->user);
        profile(104, {{11, 4}, {12, 9}});
        assert(p.session->drain(std::chrono::steady_clock::now(), {}).status == Status::Timeout);
        profile(106, {{11, 4}, {12, 9}});
        assert(p.session->drain(Deadline::max(), {}).status == Status::Ok);
    }
    registry.pop_back();
    {
        // Without a server profiler the run is still possible and says so.
        auto p = prepare(2);
        assert(subscriptions == 0);
        assert(p.streams.capture->descriptor().backend_details.at("pipewire.server_xrun_monitor").starts_with("unavailable"));
    }
    assert(subscriptions == 0 && loops == 0 && streams == 0 && connections == 0);
    std::cout << "native PipeWire duplex passed selection, clock, alignment, continuity, fault, profiler and cleanup tests\n";
}
