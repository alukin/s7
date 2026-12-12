// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
//
// Native PipeWire single-clock duplex. Capture and playback are two streams of
// one client (one thread loop, context and core) in one node group, so one
// driver schedules both in the same graph cycle on the client's data thread.
// Every cycle checks that both streams follow the same driver clock at the
// requested rate and that the clock position advanced by exactly the previous
// cycle's duration. A skipped cycle, an xrun recovery or a partial buffer is a
// terminal fault: samples are never dropped or inserted silently.
//
// Output starts with queue_frames of silence counted from the capture stream's
// first cycle position, so the in-to-out delay through S7 is exactly the queue
// whichever stream PipeWire activates first.
#include "pipewire_duplex.hpp"
#include "callback_stream.hpp"

#include <pipewire/pipewire.h>
#include <spa/param/profiler.h>
#include <spa/pod/iter.h>
#include <spa/pod/parser.h>
#include <spa/buffer/meta.h>
#include <spa/node/io.h>
#include <spa/param/audio/format-utils.h>

#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <algorithm>
#include <atomic>
#include <limits>
#include <cerrno>
#include <chrono>
#include <optional>
#include <stdexcept>
#include <string>

namespace s7::audio {
using namespace hardware;
void initialize_pipewire();
namespace detail {
namespace {

// Backend-scoped native_error values of ContinuityLost/InvalidConfiguration
// faults raised by the per-cycle checks (negative PipeWire errno otherwise).
namespace fault {
constexpr int cycle_skipped = 1;         // Clock position != previous position + duration.
constexpr int xrun_recover = 2;          // The driver reported an xrun recovery cycle.
constexpr int capture_no_buffer = 3;     // No capture buffer in a cycle.
constexpr int capture_discontinuity = 4; // Buffer flagged corrupted or discontinuous.
constexpr int capture_partial = 5;       // Capture buffer shorter or longer than the cycle.
constexpr int playback_no_buffer = 6;    // No playback buffer in a cycle.
constexpr int playback_size = 7;         // Playback request differs from the cycle.
constexpr int no_position = 8;           // No clock position io area.
constexpr int graph_rate = 9;            // Graph rate differs from the stream rate.
constexpr int driver_changed = 10;       // The streams follow a different driver.
constexpr int server_xrun = 11;          // The server profiler counted an xrun of a watched node.
} // namespace fault

spa_audio_format pipewire_format(SignalType type) noexcept {
    return type == SignalType::F32 ? SPA_AUDIO_FORMAT_F32 : type == SignalType::I16 ? SPA_AUDIO_FORMAT_S16
                                                                                    : SPA_AUDIO_FORMAT_S32;
}

class Session;
class Endpoint final : public CallbackStream {
public:
    Endpoint(Descriptor descriptor, std::shared_ptr<Session> session)
        : CallbackStream(std::move(descriptor)), session_(std::move(session)) {}
    ~Endpoint() override { stop(); }

protected:
    Status do_start(Deadline, std::stop_token) override;
    void do_stop() noexcept override;

private:
    std::shared_ptr<Session> session_;
};

class Session final : public PipeWireDuplex, public std::enable_shared_from_this<Session> {
public:
    ~Session() override { close(); }

    DuplexStreams prepare(const Request& input, const Request& output) {
        const auto registry = pipewire_registry_snapshot();
        const auto targets = select_duplex_targets(registry, input.device);
        const auto clocks = pipewire_clock_names({targets.capture_id, targets.playback_id});
        require_shared_clock(clocks.at(0), clocks.at(1));
        auto in = audio_descriptor(input);
        auto out = audio_descriptor(output);
        const auto id = boost::uuids::to_string(boost::uuids::random_generator{}());
        in.session_id = out.session_id = id;
        in.clock_id = out.clock_id = "pipewire:group:" + id;
        rate_ = static_cast<std::uint32_t>(input.rate.numerator);
        startup_ = output.queue_frames;
        in.backend_details["startup_silence_frames"] = std::to_string(startup_);
        in.backend_details["pipewire.device_id"] = targets.device_id;
        in.backend_details["pipewire.capture_node"] = targets.capture_node;
        in.backend_details["pipewire.playback_node"] = targets.playback_node;
        in.backend_details["pipewire.clock_name"] = clocks[0];
        in.backend_details["clock"] = "one PipeWire driver, checked every cycle";
        profiler_ = std::ranges::any_of(registry, [](const RegistryObject& o) { return o.profiler; });
        in.backend_details["pipewire.server_xrun_monitor"] =
            profiler_ ? "profiler: an xrun of the device or stream nodes stops the run (native_error 11)"
                      : "unavailable: the server has no profiler (libpipewire-module-profiler)";
        out.backend_details = in.backend_details;
        auto capture = std::make_unique<Endpoint>(std::move(in), shared_from_this());
        auto playback = std::make_unique<Endpoint>(std::move(out), shared_from_this());
        capture_ = capture.get();
        playback_ = playback.get();
        open(input, output, id, targets);
        return {std::move(capture), std::move(playback)};
    }
    void limit(std::uint64_t frames) override {
        if (!frames || armed_) throw std::logic_error("set a positive duplex frame limit before activation");
        playback_->limit_playback(frames);
        input_left_ = frames;
    }
    DrainResult drain(Deadline deadline, std::stop_token stop) override {
        if (!loop_) return {Status::Disconnected};
        return playback_->wait_for_drain(deadline, stop, [&]() -> std::optional<DrainResult> {
            // With the profiler, also wait until it has reported the cycle
            // after the final frames: a cycle's xrun can appear in the next
            // sample, so no xrun within the run goes unseen.
            if (drained_.load(std::memory_order_acquire) &&
                (!profiler_ || monitor_end_.load(std::memory_order_acquire) > final_end_.load(std::memory_order_acquire)))
                return DrainResult{};
            return std::nullopt;
        });
    }
    void start(Direction direction) {
        if (!loop_ || !input_left_) throw std::logic_error("duplex session is not prepared for a finite run");
        if (direction == Direction::Playback) {
            armed_ = true;
            return;
        }
        if (!armed_) throw std::logic_error("arm duplex playback before capture");
        pw_thread_loop_lock(loop_);
        const int playback = pw_stream_set_active(playback_side_.stream, true);
        const int capture = pw_stream_set_active(capture_side_.stream, true);
        pw_thread_loop_unlock(loop_);
        if (playback < 0 || capture < 0) throw std::runtime_error("PipeWire duplex activation failed");
    }
    void close() noexcept {
        if (!loop_) return;
        if (loop_started_) pw_thread_loop_lock(loop_);
        monitor_.reset();
        tracker_.reset();
        for (auto* side : {&capture_side_, &playback_side_})
            if (side->stream) {
                pw_stream_destroy(side->stream);
                side->stream = nullptr;
            }
        if (core_) {
            pw_core_disconnect(core_);
            core_ = nullptr;
        }
        if (loop_started_) {
            pw_thread_loop_unlock(loop_);
            pw_thread_loop_stop(loop_);
            loop_started_ = false;
        }
        if (context_) {
            pw_context_destroy(context_);
            context_ = nullptr;
        }
        pw_thread_loop_destroy(loop_);
        loop_ = nullptr;
    }

private:
    struct Side {
        Session* session{};
        bool capture{};
        pw_stream* stream{};
        spa_hook hook{};
        pw_stream_state state{PW_STREAM_STATE_UNCONNECTED}; // Thread-loop lock.
        std::atomic<spa_io_position*> position{};
        bool seen{}; // Data thread only, like the fields below.
        std::uint64_t last_position{}, last_duration{};
    };

    void open(const Request& input, const Request& output, const std::string& id, const DuplexTargets& targets) {
        initialize_pipewire();
        capture_side_.session = playback_side_.session = this;
        capture_side_.capture = true;
        loop_ = pw_thread_loop_new("s7-audio-duplex", nullptr);
        if (!loop_) throw std::runtime_error("PipeWire thread loop allocation failed");
        context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
        if (!context_) throw std::runtime_error("PipeWire context allocation failed");
        if (pw_thread_loop_start(loop_) < 0) throw std::runtime_error("PipeWire loop start failed");
        loop_started_ = true;
        pw_thread_loop_lock(loop_);
        struct Unlock {
            pw_thread_loop* loop;
            ~Unlock() { pw_thread_loop_unlock(loop); }
        } unlock{loop_};
        core_ = pw_context_connect(context_, nullptr, 0);
        if (!core_) throw std::runtime_error("PipeWire server unavailable");
        const auto group = "s7-duplex-" + id;
        if (profiler_)
            monitor_ = subscribe_profiler(context_, core_, [this](const spa_pod* pod) { on_profile(pod); },
                                          [this] { pw_thread_loop_signal(loop_, false); });
        connect(capture_side_, input, group, targets.capture_node);
        connect(playback_side_, output, group, targets.playback_node);
        // Bounded preparation; no samples flow while both streams are inactive.
        timespec deadline{};
        pw_thread_loop_get_time(loop_, &deadline, 3'000'000'000LL);
        const auto settling = [&](const Side& s) {
            return s.state == PW_STREAM_STATE_UNCONNECTED || s.state == PW_STREAM_STATE_CONNECTING;
        };
        while (settling(capture_side_) || settling(playback_side_) || (monitor_ && !monitor_->bound()))
            if (pw_thread_loop_timed_wait_full(loop_, &deadline) < 0) break;
        const bool ready = capture_side_.state == PW_STREAM_STATE_PAUSED &&
                           playback_side_.state == PW_STREAM_STATE_PAUSED &&
                           capture_->callback_status() == Status::Ok && playback_->callback_status() == Status::Ok;
        if (!ready) throw std::runtime_error("PipeWire duplex preparation failed or timed out (server/target unavailable)");
        if (monitor_ && !monitor_->bound()) throw std::runtime_error("PipeWire profiler did not bind in time");
        if (monitor_)
            tracker_ = std::make_unique<XrunTracker>(std::vector<std::uint32_t>{
                targets.capture_id, targets.playback_id, pw_stream_get_node_id(capture_side_.stream),
                pw_stream_get_node_id(playback_side_.stream)});
    }
    void connect(Side& side, const Request& r, const std::string& group, const std::string& target) {
        const auto rate = std::to_string(r.rate.numerator);
        const auto latency = std::to_string(r.block_frames) + "/" + rate;
        const auto graph_rate = "1/" + rate;
        auto* props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY,
                                        side.capture ? "Capture" : "Playback", PW_KEY_MEDIA_ROLE, "Production",
                                        PW_KEY_NODE_LATENCY, latency.c_str(), PW_KEY_NODE_RATE, graph_rate.c_str(),
                                        PW_KEY_NODE_GROUP, group.c_str(), PW_KEY_STREAM_DONT_REMIX, "true",
                                        PW_KEY_NODE_DONT_RECONNECT, "true", PW_KEY_TARGET_OBJECT, target.c_str(),
                                        nullptr);
        if (!props) throw std::runtime_error("PipeWire properties allocation failed");
        pw_properties_set(props, "node.dont-move", "true");
        pw_properties_set(props, "node.dont-fallback", "true");
        side.stream = pw_stream_new(core_, side.capture ? "S7 duplex capture" : "S7 duplex playback", props);
        if (!side.stream) throw std::runtime_error("PipeWire stream creation failed");
        pw_stream_add_listener(side.stream, &side.hook, &events(), &side);
        std::uint8_t pod_buffer[2048];
        auto builder = SPA_POD_BUILDER_INIT(pod_buffer, sizeof(pod_buffer));
        spa_audio_info_raw raw{};
        raw.format = pipewire_format(r.type);
        raw.rate = static_cast<std::uint32_t>(r.rate.numerator);
        raw.channels = static_cast<std::uint32_t>(r.channels.size());
        raw.flags = SPA_AUDIO_FLAG_UNPOSITIONED;
        const spa_pod* params[] = {spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &raw)};
        const auto flags = static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS |
                                                        PW_STREAM_FLAG_RT_PROCESS | PW_STREAM_FLAG_INACTIVE);
        if (pw_stream_connect(side.stream, side.capture ? PW_DIRECTION_INPUT : PW_DIRECTION_OUTPUT, PW_ID_ANY, flags,
                              params, 1) < 0)
            throw std::runtime_error("PipeWire duplex stream connection failed");
    }
    static const pw_stream_events& events() {
        static const auto e = [] {
            pw_stream_events v{};
            v.version = PW_VERSION_STREAM_EVENTS;
            v.state_changed = [](void* p, pw_stream_state old, pw_stream_state next, const char*) {
                auto& side = *static_cast<Side*>(p);
                side.state = next;
                if (next == PW_STREAM_STATE_ERROR || (next == PW_STREAM_STATE_UNCONNECTED && old != PW_STREAM_STATE_UNCONNECTED))
                    side.session->fail(Status::Disconnected);
                pw_thread_loop_signal(side.session->loop_, false);
            };
            v.param_changed = [](void* p, std::uint32_t id, const spa_pod* param) {
                if (id != SPA_PARAM_Format || !param) return;
                auto& side = *static_cast<Side*>(p);
                const auto& r = (side.capture ? side.session->capture_ : side.session->playback_)->descriptor().actual;
                spa_audio_info_raw raw{};
                if (spa_format_audio_raw_parse(param, &raw) < 0 || raw.format != pipewire_format(r.type) ||
                    raw.rate != r.rate.numerator || raw.channels != r.channels.size())
                    side.session->fail(Status::InvalidConfiguration);
            };
            v.io_changed = [](void* p, std::uint32_t id, void* area, std::uint32_t size) {
                auto& side = *static_cast<Side*>(p);
                if (id == SPA_IO_Position)
                    side.position.store(area && size >= sizeof(spa_io_position) ? static_cast<spa_io_position*>(area)
                                                                                : nullptr,
                                        std::memory_order_release);
            };
            v.drained = [](void* p) {
                auto& side = *static_cast<Side*>(p);
                if (!side.capture) side.session->drained_.store(true, std::memory_order_release);
            };
            v.process = [](void* p) {
                auto& side = *static_cast<Side*>(p);
                if (side.capture) side.session->capture_cycle(side);
                else side.session->playback_cycle(side);
            };
            return v;
        }();
        return e;
    }
    // Loop thread: profiler samples, in driver-cycle order.
    void on_profile(const spa_pod* pod) noexcept {
        if (!tracker_) return;
        try {
            for (const auto& sample : parse_profile(pod)) {
                const auto start = published_start_.load(std::memory_order_acquire);
                if (tracker_->observe(sample, start, start != not_started)) fail(Status::ContinuityLost, fault::server_xrun);
            }
            monitor_end_.store(tracker_->observed_end(), std::memory_order_release);
        } catch (...) {
            fail(Status::BackendError);
        }
    }
    void fail(Status status, int native_error = 0) noexcept {
        capture_->fault(status, native_error);
        playback_->fault(status, native_error);
    }
    // Data thread: both streams of this client run here, once per graph cycle.
    bool cycle(Side& side) noexcept {
        if (capture_->callback_status() != Status::Ok || playback_->callback_status() != Status::Ok) return false;
        const auto* position = side.position.load(std::memory_order_acquire);
        if (!position) {
            fail(Status::BackendError, fault::no_position);
            return false;
        }
        const auto& clock = position->clock;
        if (clock.rate.num != 1 || clock.rate.denom != rate_) {
            fail(Status::InvalidConfiguration, fault::graph_rate); // The graph would resample this stream.
            return false;
        }
        if (clock_id_ && *clock_id_ != clock.id) {
            fail(Status::InvalidConfiguration, fault::driver_changed); // The streams follow different drivers.
            return false;
        }
        clock_id_ = clock.id;
        if ((clock.flags & SPA_IO_CLOCK_FLAG_XRUN_RECOVER) ||
            (side.seen && clock.position != side.last_position + side.last_duration)) {
            fail(Status::ContinuityLost, (clock.flags & SPA_IO_CLOCK_FLAG_XRUN_RECOVER) ? fault::xrun_recover : fault::cycle_skipped);
            return false;
        }
        side.seen = true;
        side.last_position = clock.position;
        side.last_duration = clock.duration;
        return true;
    }
    void capture_cycle(Side& side) noexcept {
        if (!cycle(side)) return;
        auto* buffer = pw_stream_dequeue_buffer(side.stream);
        if (!buffer) {
            fail(Status::ContinuityLost, fault::capture_no_buffer);
            return;
        }
        const auto stride = capture_->descriptor().actual.frame_bytes();
        auto* b = buffer->buffer;
        if (!b || b->n_datas != 1 || !b->datas[0].chunk) {
            fail(Status::BackendError);
            pw_stream_queue_buffer(side.stream, buffer);
            return;
        }
        auto& data = b->datas[0];
        auto& chunk = *data.chunk;
        const auto* header = static_cast<const spa_meta_header*>(
            spa_buffer_find_meta_data(b, SPA_META_Header, sizeof(spa_meta_header)));
        const bool corrupted = (static_cast<std::uint32_t>(chunk.flags) & SPA_CHUNK_FLAG_CORRUPTED) ||
                               (header && ((header->flags & SPA_META_HEADER_FLAG_CORRUPTED) ||
                                           (capture_started_ && (header->flags & SPA_META_HEADER_FLAG_DISCONT))));
        const bool silence = (static_cast<std::uint32_t>(chunk.flags) & SPA_CHUNK_FLAG_EMPTY) || (header && (header->flags & SPA_META_HEADER_FLAG_GAP));
        if (corrupted) fail(Status::ContinuityLost, fault::capture_discontinuity);
        else if (chunk.offset > data.maxsize || chunk.size > data.maxsize - chunk.offset || chunk.size % stride ||
                 (chunk.stride && chunk.stride != static_cast<std::int32_t>(stride)) || (!silence && !data.data))
            fail(Status::BackendError);
        else if (chunk.size / stride != side.last_duration)
            fail(Status::ContinuityLost, fault::capture_partial); // A partial cycle would shift every later sample.
        else {
            if (!capture_started_) {
                capture_started_ = true;
                capture_start_ = side.last_position;
                published_start_.store(capture_start_, std::memory_order_release);
            }
            const auto frames = std::min<std::uint64_t>(chunk.size / stride, input_left_);
            if (silence) capture_->capture_silence(frames);
            else capture_->capture(static_cast<const std::byte*>(data.data) + chunk.offset, frames);
            input_left_ -= frames;
        }
        if (const auto result = pw_stream_queue_buffer(side.stream, buffer); result < 0)
            fail(Status::BackendError, result);
    }
    void playback_cycle(Side& side) noexcept {
        if (flush_requested_ || !cycle(side)) return;
        auto* buffer = pw_stream_dequeue_buffer(side.stream);
        if (!buffer) {
            fail(Status::ContinuityLost, fault::playback_no_buffer);
            return;
        }
        const auto stride = playback_->descriptor().actual.frame_bytes();
        auto* b = buffer->buffer;
        if (!b || b->n_datas != 1 || !b->datas[0].chunk || !b->datas[0].data) {
            fail(Status::BackendError);
            pw_stream_queue_buffer(side.stream, buffer);
            return;
        }
        auto& data = b->datas[0];
        const auto frames = static_cast<std::size_t>(
            std::min<std::uint64_t>(data.maxsize / stride, buffer->requested ? buffer->requested : side.last_duration));
        if (frames != side.last_duration) {
            fail(Status::ContinuityLost, fault::playback_size);
            pw_stream_queue_buffer(side.stream, buffer);
            return;
        }
        // Silence up to capture start + queue, then the processed capture.
        std::size_t silence = frames;
        if (capture_started_) {
            const auto end = capture_start_ + startup_;
            silence = end > side.last_position ? static_cast<std::size_t>(std::min<std::uint64_t>(end - side.last_position, frames))
                                               : 0;
        }
        auto* out = static_cast<std::byte*>(data.data);
        std::memset(out, 0, silence * stride);
        bool final_buffer = false;
        if (frames > silence) final_buffer = playback_->playback(out + silence * stride, frames - silence);
        auto& chunk = *data.chunk;
        chunk.offset = 0;
        chunk.stride = static_cast<std::int32_t>(stride);
        chunk.size = static_cast<std::uint32_t>(frames * stride);
        chunk.flags = 0;
        buffer->size = frames;
        if (const auto result = pw_stream_queue_buffer(side.stream, buffer); result < 0)
            fail(Status::BackendError, result);
        else if (final_buffer && playback_->callback_status() == Status::Ok && !playback_->cancelled()) {
            flush_requested_ = true;
            final_end_.store(side.last_position + side.last_duration, std::memory_order_release);
            if (const auto error = pw_stream_flush(side.stream, true); error < 0) fail(Status::BackendError, error);
        }
    }

    pw_thread_loop* loop_{};
    pw_context* context_{};
    pw_core* core_{};
    bool loop_started_{};
    Side capture_side_, playback_side_;
    Endpoint *capture_{}, *playback_{};
    std::uint32_t rate_{};
    std::size_t startup_{};
    bool armed_{};
    std::atomic<bool> drained_{};
    // Server xrun monitor: subscription and tracker live on the loop thread.
    static constexpr std::uint64_t not_started = std::numeric_limits<std::uint64_t>::max();
    bool profiler_{};
    std::unique_ptr<ProfilerSubscription> monitor_;
    std::unique_ptr<XrunTracker> tracker_;
    std::atomic<std::uint64_t> published_start_{not_started}, final_end_{not_started}, monitor_end_{};
    // Data thread only after activation (set before it).
    std::uint64_t input_left_{}, capture_start_{};
    std::optional<std::uint32_t> clock_id_;
    bool capture_started_{}, flush_requested_{};
};

Status Endpoint::do_start(Deadline, std::stop_token) {
    session_->start(descriptor().actual.direction);
    return Status::Ok;
}
void Endpoint::do_stop() noexcept { session_->close(); }

} // namespace

std::vector<ProfileSample> parse_profile(const spa_pod* pod) {
    std::vector<ProfileSample> samples;
    if (!pod || !spa_pod_is_struct(pod)) return samples;
    const spa_pod* object{};
    SPA_POD_STRUCT_FOREACH(reinterpret_cast<const spa_pod_struct*>(pod), object) {
        if (!spa_pod_is_object_type(object, SPA_TYPE_OBJECT_Profiler)) continue;
        ProfileSample sample;
        bool clock = false;
        const spa_pod_prop* prop{};
        SPA_POD_OBJECT_FOREACH(reinterpret_cast<const spa_pod_object*>(object), prop) {
            if (prop->key == SPA_PROFILER_clock) {
                std::int32_t flags{}, id{};
                const char* name{};
                std::int64_t nsec{}, position{}, duration{};
                spa_fraction rate{};
                clock = spa_pod_parse_struct(&prop->value, SPA_POD_Int(&flags), SPA_POD_Int(&id), SPA_POD_String(&name),
                                             SPA_POD_Long(&nsec), SPA_POD_Fraction(&rate), SPA_POD_Long(&position),
                                             SPA_POD_Long(&duration)) >= 0 &&
                        position >= 0 && duration >= 0;
                sample.clock_id = static_cast<std::uint32_t>(id);
                sample.position = static_cast<std::uint64_t>(position);
                sample.duration = static_cast<std::uint64_t>(duration);
            } else if (prop->key == SPA_PROFILER_driverBlock || prop->key == SPA_PROFILER_followerBlock) {
                std::int32_t id{}, status{}, xruns{-1};
                const char* name{};
                std::int64_t prev{}, signal{}, awake{}, finish{};
                spa_fraction latency{};
                if (spa_pod_parse_struct(&prop->value, SPA_POD_Int(&id), SPA_POD_String(&name), SPA_POD_Long(&prev),
                                         SPA_POD_Long(&signal), SPA_POD_Long(&awake), SPA_POD_Long(&finish),
                                         SPA_POD_Int(&status), SPA_POD_Fraction(&latency), SPA_POD_OPT_Int(&xruns)) >= 0 &&
                    xruns >= 0)
                    sample.xruns.emplace_back(static_cast<std::uint32_t>(id), static_cast<std::uint32_t>(xruns));
            }
        }
        if (clock) samples.push_back(std::move(sample));
    }
    return samples;
}

bool XrunTracker::observe(const ProfileSample& sample, std::uint64_t capture_start, bool capture_started) {
    bool watched = false, xrun = false;
    for (const auto& [node, count] : sample.xruns) {
        if (std::ranges::find(nodes_, node) == nodes_.end()) continue;
        watched = true;
        const auto base = std::ranges::find(base_, node, &std::pair<std::uint32_t, std::uint32_t>::first);
        if (base == base_.end()) {
            base_.emplace_back(node, count);
        } else if (count != base->second) {
            // The rise belongs to this or an earlier cycle. Conservatively,
            // a cycle ending after capture started belongs to the run.
            if (capture_started && sample.position + sample.duration > capture_start) xrun = true;
            else base->second = count;
        }
    }
    if (watched) observed_end_ = std::max(observed_end_, sample.position + sample.duration);
    return xrun;
}

DuplexTargets select_duplex_targets(const std::vector<RegistryObject>& objects, std::string_view selector) {
    const auto matches = [&](const RegistryObject& o) {
        return o.name == selector || o.serial == selector || std::to_string(o.id) == selector;
    };
    // A device selector, or the selector of one of its nodes (as listed for
    // AudioSource); either names the same capture/playback node pair.
    std::optional<std::string> device_id;
    for (const bool device : {true, false}) {
        for (const auto& o : objects)
            if (!o.profiler && o.device == device && matches(o)) {
                const auto id = device ? std::to_string(o.id) : o.device_id;
                if (device_id || id.empty())
                    throw std::invalid_argument("PipeWire duplex selector is ambiguous or names no device: " +
                                                std::string(selector));
                device_id = id;
            }
        if (device_id) break;
    }
    if (!device_id)
        throw std::invalid_argument("PipeWire duplex device or node not found: " + std::string(selector));
    DuplexTargets result{*device_id, {}, {}};
    for (const auto& o : objects) {
        if (o.device || o.device_id != result.device_id) continue;
        std::string* slot = o.media_class == "Audio/Source" ? &result.capture_node
                            : o.media_class == "Audio/Sink" ? &result.playback_node
                                                            : nullptr;
        if (!slot) continue;
        if (!slot->empty() || o.name.empty())
            throw std::invalid_argument("PipeWire duplex device must have exactly one named capture and one named playback node");
        *slot = o.name;
        (slot == &result.capture_node ? result.capture_id : result.playback_id) = o.id;
    }
    if (result.capture_node.empty() || result.playback_node.empty())
        throw std::invalid_argument("PipeWire duplex device must have exactly one capture and one playback node: " +
                                    std::string(selector));
    return result;
}

void require_shared_clock(const std::string& capture, const std::string& playback) {
    if (capture.empty() || capture != playback)
        throw std::invalid_argument(
            "PipeWire duplex capture and playback nodes use different clocks (" + (capture.empty() ? "?" : capture) +
            ", " + (playback.empty() ? "?" : playback) +
            "), so PipeWire would adaptively resample one side; select the card's Pro Audio profile or give both "
            "nodes one clock.name");
}

DuplexStreams prepare_pipewire_duplex(const Request& input, const Request& output, std::weak_ptr<PipeWireDuplex>& slot) {
    validate_audio(input);
    validate_audio(output);
    if (input.direction != Direction::Capture || output.direction != Direction::Playback || input.rate != output.rate)
        throw std::invalid_argument("duplex requires a capture and a playback request at one rate");
    if (input.device != output.device || input.device.empty() || input.device == "default")
        throw std::invalid_argument("PipeWire duplex requires one explicit device for capture and playback");
    if (!input.options.empty() || !output.options.empty())
        throw std::invalid_argument("PipeWire duplex monitoring takes no options; underruns are always faults");
    if (output.queue_frames < input.block_frames)
        throw std::invalid_argument("duplex playback queue must hold one input block");
    if (!slot.expired()) throw std::logic_error("duplex session already prepared");
    auto session = std::make_shared<Session>();
    auto streams = session->prepare(input, output);
    slot = session;
    return streams;
}
} // namespace detail
} // namespace s7::audio
