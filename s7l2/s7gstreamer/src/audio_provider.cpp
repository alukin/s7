// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
//
// GS-A1: an external S7 hardware provider (ABI v2) for backend "gstreamer".
// A capture endpoint pulls exact raw PCM from `<fragment> ! capsfilter !
// appsink`; a playback endpoint pushes accepted frames through `appsrc !
// <fragment>`. Each endpoint owns one pipeline. The S7 graph runs on the
// hardware::Run owner thread; GStreamer threads only move bounded buffers.
#include "audio_provider.hpp"
#include "gst_common.hpp"
#include "live_audio.hpp"
#include "live_pipewire.hpp"
#include "realtime_threads.hpp"
#include <s7/timestamp_continuity.hpp>
#include <s7/realtime.hpp>

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/audio/audio.h>

#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <mutex>
#include <thread>

namespace s7gst {
namespace {
using namespace s7::hardware;
using Clock = std::chrono::steady_clock;

const char* audio_format(s7::SignalType type) {
    switch (type) {
    case s7::SignalType::I16: return GST_AUDIO_NE(S16);
    case s7::SignalType::I32: return GST_AUDIO_NE(S32);
    case s7::SignalType::F32: return GST_AUDIO_NE(F32);
    default: throw std::invalid_argument("GStreamer audio supports I16, I32 and F32 interleaved PCM");
    }
}

// Exact application caps. No channel mask: channel "k" is interleaved position k.
CapsPtr request_caps(const Request& r) {
    if (r.rate.denominator != 1 || r.rate.numerator > static_cast<std::uint64_t>(G_MAXINT))
        throw std::invalid_argument("GStreamer audio requires an integral sample rate");
    for (std::size_t i = 0; i < r.channels.size(); ++i)
        if (r.channels[i] != std::to_string(i))
            throw std::invalid_argument("GStreamer audio channels must be \"0\"..\"n-1\" in interleaved order");
    return CapsPtr(gst_caps_new_simple("audio/x-raw", "format", G_TYPE_STRING, audio_format(r.type),
                                       "rate", G_TYPE_INT, static_cast<int>(r.rate.numerator),
                                       "channels", G_TYPE_INT, static_cast<int>(r.channels.size()),
                                       "layout", G_TYPE_STRING, "interleaved", nullptr));
}

struct Options {
    std::string pipeline;
    bool allow_conversion{};
    std::optional<XrunPolicy> xrun; // Live duplex only.
};
Options parse_options(const Request& r) {
    Options o;
    for (const auto& [key, value] : r.options) {
        if (key == "pipeline") o.pipeline = value;
        else if (key == "allow_conversion") {
            if (value != "true" && value != "false") throw std::invalid_argument("allow_conversion must be \"true\" or \"false\"");
            o.allow_conversion = value == "true";
        } else if (key == "xrun") o.xrun = parse_xrun_policy(value);
        else throw std::invalid_argument("unknown GStreamer audio option: " + key);
    }
    if (o.pipeline.empty()) throw std::invalid_argument("GStreamer audio endpoint requires option \"pipeline\"");
    return o;
}

// Starts and stops are bounded (start_pipeline, stop_pipeline): an element
// can block in its start, as filesrc opening a FIFO without a writer does, or
// hold a stop in a read. After an abandoned start the helper thread stops the
// pipeline, and this stream no longer touches it.
struct Started {
    Status status{Status::Ok};
    GstStateChangeReturn result{GST_STATE_CHANGE_FAILURE};
    bool abandoned{};
};
Started start_playing(GstElement* pipeline, Deadline deadline, const std::function<bool()>& cancelled) {
    const auto started = start_pipeline(pipeline, deadline, cancelled);
    if (started.end == CallEnd::Returned) return {Status::Ok, started.result};
    return {started.end == CallEnd::TimedOut ? Status::Timeout : Status::Cancelled, GST_STATE_CHANGE_FAILURE,
            started.abandoned};
}

[[noreturn]] void fail(const char* endpoint, const BusError& error) {
    const auto status = negotiation_failure(error) ? Status::Unsupported : Status::BackendError;
    throw std::runtime_error(std::string("GStreamer ") + endpoint + " " + to_string(status) + ": " + error.text);
}

Descriptor describe(const Request& r, const Fragment& fragment, const GstCaps* caps, const std::string& session) {
    Descriptor d;
    d.actual = r;
    d.session_id = session;
    d.amplitude = r.type == s7::SignalType::F32 ? "float full scale +-1.0" : "signed integer full scale";
    d.native_format = caps_string(caps);
    d.conversion = fragment.conversions.empty() ? (fragment.live ? Support::Unknown : Support::Unsupported) : Support::Supported;
    d.resampling = std::ranges::find(fragment.conversions, std::string("audioresample")) != fragment.conversions.end()
        ? Support::Supported : (fragment.live ? Support::Unknown : Support::Unsupported);
    d.timestamps = r.direction == Direction::Capture ? Support::Supported : Support::Unsupported;
    d.start_interruptible = calls_can_be_abandoned ? Support::Supported : Support::Unknown;
    std::string elements;
    for (const auto& f : fragment.factories) elements += (elements.empty() ? "" : ",") + f;
    d.backend_details = {{"gstreamer_version", runtime_version()}, {"pipeline", r.options.at("pipeline")},
                         {"elements", elements}, {"application_caps", caps_string(caps)},
                         {"live", fragment.live ? "true" : "false"},
                         {"timestamp_domain", "gstreamer-buffer-pts (segment time, not ADC time)"}};
    if (!fragment.conversions.empty()) {
        std::string list;
        for (const auto& c : fragment.conversions) list += (list.empty() ? "" : ",") + c;
        d.backend_details["explicit_conversion"] = list;
    }
    return d;
}

class CaptureStream final : public Stream {
public:
    CaptureStream(Descriptor d, ElementPtr pipeline, GstAppSink* sink, CapsPtr caps)
        : Stream(std::move(d)), pipeline_(std::move(pipeline)), sink_(sink), eos_(GST_ELEMENT(sink)), caps_(std::move(caps)),
          frame_bytes_(descriptor().actual.frame_bytes()) {}
    ~CaptureStream() override { stop(); }
    bool started_live() const noexcept { return started_live_; }
    // GS-A2: check each pipewiresrc buffer for lost continuity under `policy`
    // and report the graph quantum to the playback endpoint.
    void go_live(XrunPolicy policy, std::shared_ptr<LiveShared> shared) {
        live_ = std::make_unique<Live>(policy, std::move(shared), static_cast<double>(descriptor().actual.rate.numerator));
        priority_ = std::make_unique<StreamingPriority>(pipeline_.get(), "GStreamer live capture");
    }

private:
    Status do_start(Deadline deadline, std::stop_token stop) override {
        const auto started = start_playing(pipeline_.get(), deadline,
                                           [&] { return cancelled() || stop.stop_requested(); });
        abandoned_ = started.abandoned;
        if (started.status != Status::Ok) return started.status;
        if (started.result == GST_STATE_CHANGE_FAILURE) {
            if (auto error = pending_error(pipeline_.get())) fail("capture", *error);
            throw std::runtime_error("GStreamer capture pipeline failed to start");
        }
        started_live_ = started.result == GST_STATE_CHANGE_NO_PREROLL;
        if (priority_) priority_->promote_pipewire_threads();
        return Status::Ok;
    }
    void do_stop() noexcept override {
        pending_.reset();
        if (!abandoned_) stop_pipeline(pipeline_.get());
        if (live_) {
            live_->warnings.summary();
            live_->report();
        }
    }

    Transfer do_read(std::span<std::byte> out, std::size_t frames, Deadline deadline, std::stop_token stop) override {
        while (!pending_) {
            if (cancelled() || stop.stop_requested()) return {0, Status::Cancelled};
            if (auto error = pending_error(pipeline_.get())) fail("capture", *error);
            if (Clock::now() >= deadline) return {0, Status::Timeout};
            if (live_) {
                // pipewiresrc posts clock-lost when PipeWire pauses its stream.
                BusPtr bus(gst_element_get_bus(pipeline_.get()));
                if (MessagePtr lost{gst_bus_pop_filtered(bus.get(), GST_MESSAGE_CLOCK_LOST)})
                    if (const auto status = live_gap("PipeWire paused the capture stream", 0); status != Status::Ok)
                        return {0, status};
            }
            const bool ended = eos_.reached(); // Read before pulling: queued samples precede EOS.
            SamplePtr sample(gst_app_sink_try_pull_sample(sink_, ended ? 0 : timeout_until(deadline)));
            if (sample) {
                if (const auto status = admit(sample.get()); status != Status::Ok) return {0, status};
                pending_ = std::move(sample);
                consumed_ = 0;
            } else if (ended) {
                // A source posts a streaming error before the EOS that follows
                // it, so the error may have arrived after the check above.
                if (auto error = pending_error(pipeline_.get())) fail("capture", *error);
                return {0, Status::Disconnected}; // The source ended before the requested frames.
            }
        }
        auto* buffer = gst_sample_get_buffer(pending_.get());
        GstMapInfo map;
        if (!gst_buffer_map(buffer, &map, GST_MAP_READ)) return {0, Status::BackendError};
        const auto available = map.size / frame_bytes_ - consumed_;
        const auto count = std::min(frames, available);
        std::memcpy(out.data(), map.data + consumed_ * frame_bytes_, count * frame_bytes_);
        gst_buffer_unmap(buffer, &map); // Release the map before the sample.
        Transfer result{count, Status::Ok};
        if (consumed_ == 0 && GST_BUFFER_PTS_IS_VALID(buffer))
            result.time = Timestamp{static_cast<std::int64_t>(GST_BUFFER_PTS(buffer)), "gstreamer-buffer-pts", "segment"};
        consumed_ += count;
        if (live_) live_->shared->capture_remaining.store(available - count, std::memory_order_relaxed);
        if (consumed_ * frame_bytes_ == gst_buffer_get_size(buffer)) pending_.reset();
        return result;
    }

    // Caps must stay exactly as requested; a payload must hold whole frames;
    // a flagged or offset gap is lost continuity, never silently bridged.
    Status admit(GstSample* sample) {
        auto* caps = gst_sample_get_caps(sample);
        auto* buffer = gst_sample_get_buffer(sample);
        if (!caps || !buffer || !gst_caps_is_fixed(caps) || !gst_caps_is_subset(caps, caps_.get()))
            return Status::InvalidConfiguration;
        if (negotiated_ && !gst_caps_is_equal(caps, negotiated_.get())) return Status::InvalidConfiguration;
        if (!negotiated_) negotiated_.reset(gst_caps_ref(caps));
        const auto size = gst_buffer_get_size(buffer);
        if (!size || size % frame_bytes_) return Status::BackendError;
        if (live_) return admit_live(buffer, size / frame_bytes_);
        if (received_ && GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DISCONT)) return Status::ContinuityLost;
        if (received_ && GST_BUFFER_OFFSET_IS_VALID(buffer) && next_offset_ != GST_BUFFER_OFFSET_NONE &&
            GST_BUFFER_OFFSET(buffer) != next_offset_) return Status::ContinuityLost;
        next_offset_ = GST_BUFFER_OFFSET_END_IS_VALID(buffer) ? GST_BUFFER_OFFSET_END(buffer) : GST_BUFFER_OFFSET_NONE;
        ++received_;
        return Status::Ok;
    }

    // A live buffer that is flagged, or whose timestamp moved against the
    // frame count (a skipped or repeated graph cycle, or a rate that differs
    // from the request), is lost continuity: a warning or a stop by policy.
    Status admit_live(GstBuffer* buffer, std::size_t frames) {
        auto& quantum = live_->shared->quantum;
        const auto seen = quantum.load(std::memory_order_relaxed);
        if (frames > seen) quantum.store(frames, std::memory_order_relaxed);
        live_->tally(buffer, frames);
        const char* gap = nullptr;
        if (received_ && GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DISCONT)) gap = "capture buffer flagged discontinuous";
        else if (GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_CORRUPTED)) gap = "capture buffer flagged corrupted";
        // Offset by 1 s: the check reads a zero time as "no timestamps".
        else if (GST_BUFFER_PTS_IS_VALID(buffer) &&
                 live_->continuity.observe(1.0 + static_cast<double>(GST_BUFFER_PTS(buffer)) / GST_SECOND, frames))
            gap = "capture timestamps shifted against the frame count";
        ++received_;
        return gap ? live_gap(gap, frames) : Status::Ok;
    }
    Status live_gap(const char* what, std::size_t frames) {
        if (live_->policy == XrunPolicy::Fault) {
            std::fprintf(stderr, "s7gstreamer: stopping: %s\n", what);
            return Status::ContinuityLost;
        }
        live_->warnings.add(frames, what);
        return Status::Ok;
    }

    struct Live {
        Live(XrunPolicy p, std::shared_ptr<LiveShared> s, double rate)
            : policy(p), shared(std::move(s)), continuity(rate) {}
        XrunPolicy policy;
        std::shared_ptr<LiveShared> shared;
        s7::hardware::TimestampContinuity continuity;
        WarningCounter warnings{"live capture continuity lost"};
        // Diagnostics: buffer sizes and the rate the timestamps imply.
        std::uint64_t buffers = 0, frames = 0, smallest = 0, largest = 0, first_pts = 0, last_pts = 0, last_frames = 0;
        void tally(GstBuffer* buffer, std::size_t n) {
            smallest = buffers ? std::min<std::uint64_t>(smallest, n) : n;
            largest = std::max<std::uint64_t>(largest, n);
            if (GST_BUFFER_PTS_IS_VALID(buffer)) {
                if (!buffers) first_pts = GST_BUFFER_PTS(buffer);
                else frames += last_frames;
                last_pts = GST_BUFFER_PTS(buffer);
            }
            last_frames = n;
            ++buffers;
        }
        void report() const {
            const double span = static_cast<double>(last_pts - first_pts) / GST_SECOND;
            std::fprintf(stderr, "s7gstreamer live capture: %llu buffers of %llu..%llu frames; %.1f frames/s by timestamps\n",
                         static_cast<unsigned long long>(buffers), static_cast<unsigned long long>(smallest),
                         static_cast<unsigned long long>(largest), span > 0 ? static_cast<double>(frames) / span : 0.0);
        }
    };
    std::unique_ptr<Live> live_;
    std::unique_ptr<StreamingPriority> priority_; // Live pipelines only.
    ElementPtr pipeline_;
    GstAppSink* sink_; // Owned by pipeline_.
    AppSinkEos eos_;
    CapsPtr caps_, negotiated_;
    SamplePtr pending_; // At most one partially consumed input buffer.
    std::size_t consumed_{};
    const std::size_t frame_bytes_;
    std::uint64_t received_{};
    guint64 next_offset_{GST_BUFFER_OFFSET_NONE};
    bool started_live_{};
    bool abandoned_{}; // The helper thread that is still starting the pipeline stops it.
};

class PlaybackStream final : public Stream, public FinitePlayback {
public:
    PlaybackStream(Descriptor d, ElementPtr pipeline, GstAppSrc* src)
        : Stream(std::move(d)), pipeline_(std::move(pipeline)), src_(src),
          frame_bytes_(descriptor().actual.frame_bytes()),
          capacity_(descriptor().actual.queue_frames * frame_bytes_) {
        prefill_.reserve(descriptor().startup_prefill_frames * frame_bytes_);
        GstAppSrcCallbacks callbacks{};
        callbacks.need_data = [](GstAppSrc*, guint, gpointer self) { static_cast<PlaybackStream*>(self)->wake(); };
        gst_app_src_set_callbacks(src_, &callbacks, this, nullptr);
    }
    ~PlaybackStream() override {
        stop();
        if (live_ && live_->probe) gst_pad_remove_probe(live_->pad.get(), live_->probe);
        { GstAppSrcCallbacks none{}; gst_app_src_set_callbacks(src_, &none, nullptr, nullptr); }
    }
    // GS-A2: queue a primer, wait for the sink's stream to run, then check
    // each S7 buffer against the sink clock as the sink receives it.
    void go_live(XrunPolicy policy, std::shared_ptr<LiveShared> shared, GstElement* sink) {
        live_ = std::make_unique<Live>(policy, std::move(shared), sink,
                                       static_cast<double>(descriptor().actual.rate.numerator));
        live_->stage.reserve(std::max<std::size_t>(max_quantum, descriptor().actual.queue_frames) * frame_bytes_);
        priority_ = std::make_unique<StreamingPriority>(pipeline_.get(), "GStreamer live playback");
        live_->pad.reset(gst_element_get_static_pad(sink, "sink"));
        if (!live_->pad) throw std::runtime_error("pipewiresink has no sink pad");
        live_->probe = gst_pad_add_probe(live_->pad.get(), GST_PAD_PROBE_TYPE_BUFFER, &PlaybackStream::on_sink_buffer,
                                         this, nullptr);
    }
    void set_frame_limit(std::uint64_t frames) override {
        if (!frames || accepted_ > frames) throw std::invalid_argument("GStreamer playback frame limit precedes accepted frames");
        limit_ = frames;
    }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        if (state() != State::Running) return {Status::BackendError};
        if (limit_ && accepted_ != *limit_) return {Status::Underflow};
        if (live_ && !live_->anchored && !anchor_live()) return {Status::BackendError};
        if (live_ && !live_->stage.empty() && !flush_stage()) return {Status::BackendError};
        if (live_ && live_->underflow.load(std::memory_order_acquire)) return {Status::Underflow};
        if (!eos_sent_ && !send_eos()) return {Status::BackendError};
        while (true) {
            if (cancelled() || stop.stop_requested()) return {Status::Cancelled};
            if (Clock::now() >= deadline) return {Status::Timeout};
            const auto slice = std::min(deadline, Clock::now() + std::chrono::milliseconds(10));
            if (auto end = wait_end(pipeline_.get(), slice)) {
                if (end->first != BusEnd::Eos) fail("playback", end->second);
                if (!live_) return {}; // Downstream EOS after the valid tail.
                break;
            }
        }
        // pipewiresink (sync=false) posts EOS once the last buffer is queued:
        // wait until its clock has passed the cycle that takes the last frame
        // (and a primer block, in case the primer was still queued).
        if (!live_->origin_set.load(std::memory_order_acquire)) return {}; // No S7 frame reached the sink.
        const auto margin = live_->startup_silence_frames + live_quantum() + descriptor().actual.block_frames;
        while (live_position() - live_->origin.load(std::memory_order_relaxed) < static_cast<double>(accepted_ + margin)) {
            if (live_->underflow.load(std::memory_order_acquire)) return {Status::Underflow};
            if (cancelled() || stop.stop_requested()) return {Status::Cancelled};
            if (auto error = pending_error(pipeline_.get())) fail("playback", *error);
            if (Clock::now() >= deadline) return {Status::Timeout};
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return {};
    }

private:
    void wake() {
        { std::lock_guard lock(mutex_); }
        ready_.notify_all();
    }
    Status do_start(Deadline deadline, std::stop_token stop) override {
        const auto started = start_playing(pipeline_.get(), deadline,
                                           [&] { return cancelled() || stop.stop_requested(); });
        abandoned_ = started.abandoned;
        if (started.status != Status::Ok) return started.status;
        if (started.result == GST_STATE_CHANGE_FAILURE) {
            if (auto error = pending_error(pipeline_.get())) fail("playback", *error);
            throw std::runtime_error("GStreamer playback pipeline failed to start");
        }
        if (priority_) priority_->promote_pipewire_threads();
        if (live_) {
            if (const auto status = start_live(deadline, stop); status != Status::Ok) return status;
        } else if (!prefill_.empty()) {
            const auto frames = prefill_.size() / frame_bytes_;
            if (push(prefill_.data(), frames, 0) != GST_FLOW_OK) throw std::runtime_error("GStreamer playback rejected prefill");
            prefill_.clear();
        }
        if (limit_ && accepted_ == *limit_ && !send_eos()) throw std::runtime_error("GStreamer playback rejected EOS");
        return Status::Ok;
    }
    void do_stop() noexcept override {
        if (!abandoned_) stop_pipeline(pipeline_.get());
        if (live_) {
            live_->warnings.summary();
            std::fprintf(stderr, "s7gstreamer live playback: %llu pushes of %llu..%llu frames, %llu shorter than the cycle\n",
                         static_cast<unsigned long long>(live_->pushes), static_cast<unsigned long long>(live_->smallest),
                         static_cast<unsigned long long>(live_->largest), static_cast<unsigned long long>(live_->short_pushes));
        }
    }

    // pipewiresink drops buffers, unreported, until its stream runs; the
    // primer (silence, not S7 data) starts it. The prefill is held until the
    // first block arrives (anchor_live), so the startup reserve lies between
    // capture and playback however long the capture stream takes to connect.
    Status start_live(Deadline deadline, std::stop_token stop) {
        // pipewiresink sizes its (at most 16) PipeWire buffers from the first
        // buffer's capacity: give the primer room for PipeWire's largest
        // quantum, but one block of content.
        const auto frames = descriptor().actual.block_frames;
        auto* primer = gst_buffer_new_allocate(nullptr, std::max<std::size_t>(frames, max_quantum) * frame_bytes_, nullptr);
        if (!primer) throw std::runtime_error("GStreamer playback primer allocation failed");
        gst_buffer_memset(primer, 0, 0, frames * frame_bytes_);
        gst_buffer_set_size(primer, static_cast<gssize>(frames * frame_bytes_));
        GST_BUFFER_OFFSET(primer) = 0;
        GST_BUFFER_OFFSET_END(primer) = frames;
        GST_BUFFER_PTS(primer) = 0;
        GST_BUFFER_DURATION(primer) = gst_util_uint64_scale_int(frames, GST_SECOND,
                                                                static_cast<int>(descriptor().actual.rate.numerator));
        if (gst_app_src_push_buffer(src_, primer) != GST_FLOW_OK)
            throw std::runtime_error("GStreamer playback rejected the primer");
        stamp_base_ = frames;
        while (live_position() <= 0.0) {
            if (cancelled() || stop.stop_requested()) return Status::Cancelled;
            if (auto error = pending_error(pipeline_.get())) fail("playback", *error);
            if (Clock::now() >= deadline) return Status::Timeout;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (limit_ && accepted_ == *limit_ && !anchor_live()) throw std::runtime_error("GStreamer playback rejected prefill");
        return Status::Ok;
    }
    // The duplex host starts playback before it reads capture, so its first
    // write arrives after activation. Queue the reserve at that first write.
    bool anchor_live() {
        live_->anchored = true;
        live_->startup_silence_frames = (capacity_ - prefill_.size()) / frame_bytes_;
        const auto first_graph_frame = stamp_base_ + live_->startup_silence_frames;
        live_->stamp_base.store(first_graph_frame, std::memory_order_release);
        if (live_->startup_silence_frames && push(nullptr, live_->startup_silence_frames, 0) != GST_FLOW_OK)
            return false;
        stamp_base_ = first_graph_frame;
        if (prefill_.empty()) return true;
        const auto ok = push(prefill_.data(), prefill_.size() / frame_bytes_, 0) == GST_FLOW_OK;
        prefill_.clear();
        return ok;
    }
    // The sink's clock: its stream's graph position, in frames.
    double live_position() {
        if (!live_->clock) live_->clock.reset(gst_element_provide_clock(live_->sink));
        if (!live_->clock) return 0.0;
        return static_cast<double>(gst_clock_get_internal_time(live_->clock.get())) *
               static_cast<double>(descriptor().actual.rate.numerator) / GST_SECOND;
    }
    std::uint64_t live_quantum() const {
        const auto seen = live_->shared->quantum.load(std::memory_order_relaxed);
        return seen ? seen : descriptor().actual.block_frames; // Before any capture buffer.
    }
    // Queues the staged frames as one buffer.
    bool flush_stage() {
        const auto n = static_cast<std::uint64_t>(live_->stage.size() / frame_bytes_);
        live_->smallest = live_->pushes ? std::min(live_->smallest, n) : n;
        live_->largest = std::max(live_->largest, n);
        if (n < live_quantum()) ++live_->short_pushes;
        ++live_->pushes;
        const auto flow = push(live_->stage.data(), n, live_->stage_first);
        live_->stage.clear();
        return flow == GST_FLOW_OK;
    }
    static GstPadProbeReturn on_sink_buffer(GstPad*, GstPadProbeInfo* info, gpointer self) {
        if (auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info)) static_cast<PlaybackStream*>(self)->check_deadline(buffer);
        return GST_PAD_PROBE_OK;
    }
    // Streaming thread, just before pipewiresink queues the buffer into its
    // PipeWire stream. The first S7 buffer sets the origin; LeadMonitor
    // reports a buffer whose lead dips below the steady lead.
    void check_deadline(GstBuffer* buffer) {
        const auto base = live_->stamp_base.load(std::memory_order_acquire);
        if (!base || !GST_BUFFER_OFFSET_IS_VALID(buffer)) return;
        const auto offset = GST_BUFFER_OFFSET(buffer);
        if (!offset) return; // The primer.
        if (!live_->probe_clock) live_->probe_clock.reset(gst_element_provide_clock(live_->sink));
        if (!live_->probe_clock) return;
        const auto time = gst_clock_get_internal_time(live_->probe_clock.get());
        if (!GST_CLOCK_TIME_IS_VALID(time)) return;
        const double position = static_cast<double>(time) *
                                static_cast<double>(descriptor().actual.rate.numerator) / GST_SECOND;
        if (offset < base) {
            if (GST_BUFFER_OFFSET_END(buffer) == base) {
                live_->reserve_position = position;
                live_->reserve_frames = base - offset;
            }
            return;
        }
        const auto first = offset - base;
        if (!live_->origin_set.load(std::memory_order_relaxed)) {
            if (live_->reserve_position) {
                // Allow one whole cycle for the sink-to-device handoff in
                // addition to the elapsed time between the two buffers.
                const auto elapsed = std::max(0.0, position - *live_->reserve_position);
                live_->monitor.set_startup_slack(static_cast<double>(live_->reserve_frames) - elapsed -
                                                 static_cast<double>(live_quantum()));
            }
            live_->origin.store(position - static_cast<double>(first), std::memory_order_relaxed);
            live_->origin_set.store(true, std::memory_order_release);
            return;
        }
        const auto frames = gst_buffer_get_size(buffer) / frame_bytes_;
        const auto lead = static_cast<double>(first) - (position - live_->origin.load(std::memory_order_relaxed));
        const auto dip = live_->monitor.observe(lead, frames, live_quantum());
        if (dip <= 0.0) return;
        if (live_->policy == XrunPolicy::Fault) {
            if (!live_->underflow.exchange(true, std::memory_order_acq_rel))
                std::fprintf(stderr, "s7gstreamer: stopping: playback buffer at frame %llu arrived %.0f frames "
                                     "later than the steady lead (tolerance %.0f)\n",
                             static_cast<unsigned long long>(first), dip, live_->monitor.tolerance());
            return;
        }
        // The sink pad exposes arrival time, not whether PipeWire played
        // silence. Report the affected buffers without claiming emergency output.
        live_->warnings.add(frames, "position " + std::to_string(first) + ", " +
                            std::to_string(static_cast<long long>(dip)) + " frames later than the steady lead");
    }

    Transfer do_write(std::span<const std::byte> in, std::size_t frames, Deadline deadline, std::stop_token stop) override {
        if (limit_) frames = std::min<std::uint64_t>(frames, *limit_ - accepted_);
        if (!frames) return {0, Status::Overflow};
        if (state() == State::Prepared) {
            // Before activation the owned prefill holds frames; no pipeline state changes.
            const auto room = descriptor().startup_prefill_frames - prefill_.size() / frame_bytes_;
            const auto count = std::min(frames, room);
            if (!count) return {0, Status::Overflow};
            prefill_.insert(prefill_.end(), in.begin(), in.begin() + static_cast<std::ptrdiff_t>(count * frame_bytes_));
            accepted_ += count;
            return {count, Status::Ok};
        }
        if (live_ && !live_->anchored) {
            if (cancelled() || stop.stop_requested()) return {0, Status::Cancelled};
            if (Clock::now() >= deadline) return {0, Status::Timeout};
            if (!anchor_live()) return {0, Status::BackendError};
        }
        std::size_t room = 0;
        {
            std::unique_lock lock(mutex_);
            while (true) {
                if (cancelled() || stop.stop_requested()) return {0, Status::Cancelled};
                if (auto error = pending_error(pipeline_.get())) { lock.unlock(); fail("playback", *error); }
                const auto staged = live_ ? live_->stage.size() : 0;
                const auto queued = gst_app_src_get_current_level_bytes(src_) + staged;
                room = queued < capacity_ ? (capacity_ - queued) / frame_bytes_ : 0;
                if (room) break;
                if (Clock::now() >= deadline) return {0, Status::Timeout};
                ready_.wait_until(lock, std::min(deadline, Clock::now() + std::chrono::milliseconds(2)));
            }
        }
        const auto count = std::min(frames, room);
        const auto first = accepted_;
        if (live_) {
            // Blocks of one capture cycle go out as one buffer, so that the
            // sink's few PipeWire buffers each carry a whole cycle.
            if (live_->underflow.load(std::memory_order_acquire)) return {0, Status::Underflow};
            if (live_->stage.empty()) live_->stage_first = first;
            live_->stage.insert(live_->stage.end(), in.begin(), in.begin() + static_cast<std::ptrdiff_t>(count * frame_bytes_));
            accepted_ += count;
            const auto staged = live_->stage.size() / frame_bytes_;
            const bool cycle_done = live_->shared->capture_remaining.load(std::memory_order_relaxed) == 0;
            const bool last = limit_ && accepted_ == *limit_;
            const auto target = std::min<std::uint64_t>(live_quantum(), descriptor().actual.queue_frames);
            if ((cycle_done || last || staged >= target) && !flush_stage()) return {count, Status::BackendError};
            if (limit_ && accepted_ == *limit_ && !send_eos()) return {count, Status::BackendError};
            return {count, Status::Ok};
        }
        if (const auto flow = push(in.data(), count, first); flow != GST_FLOW_OK)
            return {0, flow == GST_FLOW_FLUSHING ? Status::Cancelled : Status::BackendError, 0, {}, flow};
        accepted_ += count;
        if (limit_ && accepted_ == *limit_ && !send_eos()) return {count, Status::BackendError};
        return {count, Status::Ok};
    }

    // Stamp output from the accepted sample position, not from a wall clock.
    GstFlowReturn push(const std::byte* data, std::size_t frames, std::uint64_t first) {
        first += stamp_base_; // After a live primer.
        const auto rate = descriptor().actual.rate.numerator;
        auto* buffer = gst_buffer_new_allocate(nullptr, frames * frame_bytes_, nullptr);
        if (!buffer) return GST_FLOW_ERROR;
        if (data) gst_buffer_fill(buffer, 0, data, frames * frame_bytes_);
        else gst_buffer_memset(buffer, 0, 0, frames * frame_bytes_);
        GST_BUFFER_OFFSET(buffer) = first;
        GST_BUFFER_OFFSET_END(buffer) = first + frames;
        GST_BUFFER_PTS(buffer) = gst_util_uint64_scale_int(first, GST_SECOND, static_cast<int>(rate));
        GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale_int(first + frames, GST_SECOND, static_cast<int>(rate)) -
                                      GST_BUFFER_PTS(buffer);
        return gst_app_src_push_buffer(src_, buffer); // Takes the buffer.
    }
    bool send_eos() {
        eos_sent_ = gst_app_src_end_of_stream(src_) == GST_FLOW_OK;
        return eos_sent_;
    }

    std::unique_ptr<StreamingPriority> priority_; // Live pipelines only.
    ElementPtr pipeline_;
    GstAppSrc* src_; // Owned by pipeline_.
    const std::size_t frame_bytes_, capacity_;
    std::vector<std::byte> prefill_;
    std::optional<std::uint64_t> limit_;
    std::uint64_t accepted_{};
    bool eos_sent_{};
    bool abandoned_{}; // The helper thread that is still starting the pipeline stops it.
    std::uint64_t stamp_base_{};
    static constexpr std::size_t max_quantum = 8192; // PipeWire's default clock.quantum-limit.
    struct Live {
        Live(XrunPolicy p, std::shared_ptr<LiveShared> s, GstElement* e, double rate)
            : policy(p), shared(std::move(s)), sink(e), monitor(rate) {}
        XrunPolicy policy;
        std::shared_ptr<LiveShared> shared;
        GstElement* sink; // Owned by pipeline_.
        PadPtr pad;
        gulong probe{};
        std::unique_ptr<GstClock, ObjectUnref> clock;       // Owner thread.
        std::unique_ptr<GstClock, ObjectUnref> probe_clock; // Streaming thread.
        std::atomic<std::uint64_t> stamp_base{};
        std::atomic<double> origin{};
        std::atomic<bool> origin_set{}, underflow{};
        LeadMonitor monitor;                                   // Streaming thread.
        std::optional<double> reserve_position;                  // Streaming thread.
        std::uint64_t reserve_frames{};                         // Streaming thread.
        std::uint64_t startup_silence_frames{};                 // Run owner.
        WarningCounter warnings{"possible live playback gap"}; // Streaming thread; summary after stop.
        bool anchored{};
        std::vector<std::byte> stage; // Frames of the current cycle, not yet queued.
        std::uint64_t stage_first{};
        std::uint64_t pushes = 0, smallest = 0, largest = 0, short_pushes = 0; // Diagnostics.
    };
    std::unique_ptr<Live> live_;
    std::mutex mutex_;
    std::condition_variable ready_;
};

struct Built {
    Descriptor descriptor;
    ElementPtr pipeline;
    GstElement* endpoint{};
    CapsPtr caps;
    bool live{};
    std::vector<std::string> factories; // The fragment's own elements.
    std::optional<XrunPolicy> xrun;
};

Built build(const Request& r, const std::string& session) {
    ensure_initialized();
    r.validate();
    const auto options = parse_options(r);
    auto caps = request_caps(r);
    const auto role = r.direction == Direction::Capture ? Role::Source : Role::Sink;
    auto fragment = parse_fragment(options.pipeline, Media::Audio, role, options.allow_conversion);
    auto descriptor = describe(r, fragment, caps.get(), session);
    const bool live = fragment.live;
    auto factories = fragment.factories;
    const auto bytes = static_cast<guint64>(r.queue_frames * r.frame_bytes());
    if (role == Role::Source) {
        auto* filter = gst_element_factory_make("capsfilter", "s7_caps");
        auto* sink = gst_element_factory_make("appsink", "s7_appsink");
        if (!filter || !sink) throw std::runtime_error("GStreamer app elements unavailable");
        g_object_set(filter, "caps", caps.get(), nullptr);
        gst_app_sink_set_caps(GST_APP_SINK(sink), caps.get());
        g_object_set(sink, "sync", FALSE, "max-bytes", bytes, "max-buffers", static_cast<guint>(r.queue_frames),
                     "drop", FALSE, "enable-last-sample", FALSE, "emit-signals", FALSE, nullptr);
        auto pipeline = make_pipeline("s7-gstreamer-capture", std::move(fragment), {filter, sink}, role);
        return {std::move(descriptor), std::move(pipeline), sink, std::move(caps), live, std::move(factories), options.xrun};
    }
    auto* src = gst_element_factory_make("appsrc", "s7_appsrc");
    if (!src) throw std::runtime_error("GStreamer appsrc unavailable");
    g_object_set(src, "caps", caps.get(), "format", GST_FORMAT_TIME, "is-live", FALSE, "block", FALSE,
                 "max-bytes", bytes, "emit-signals", FALSE, nullptr);
    auto pipeline = make_pipeline("s7-gstreamer-playback", std::move(fragment), {src}, role);
    return {std::move(descriptor), std::move(pipeline), src, std::move(caps), live, std::move(factories), options.xrun};
}

std::unique_ptr<Stream> make_stream(Built b) {
    if (b.descriptor.actual.direction == Direction::Capture)
        return std::make_unique<CaptureStream>(std::move(b.descriptor), std::move(b.pipeline),
                                               GST_APP_SINK(b.endpoint), std::move(b.caps));
    return std::make_unique<PlaybackStream>(std::move(b.descriptor), std::move(b.pipeline), GST_APP_SRC(b.endpoint));
}

// The fragment element made by `factory`; borrowed, owned by the pipeline.
GstElement* find_factory(GstElement* pipeline, std::string_view factory) {
    GstElement* found = nullptr;
    auto* it = gst_bin_iterate_recurse(GST_BIN(pipeline));
    GValue item = G_VALUE_INIT;
    while (!found && gst_iterator_next(it, &item) == GST_ITERATOR_OK) {
        auto* element = GST_ELEMENT(g_value_get_object(&item));
        auto* f = gst_element_get_factory(element);
        if (f && factory == gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(f))) found = element;
        g_value_reset(&item);
    }
    g_value_unset(&item);
    gst_iterator_free(it);
    if (!found) throw std::logic_error("GStreamer live element missing from its pipeline");
    return found;
}
std::string string_property(GstElement* element, const char* name) {
    gchar* value = nullptr;
    g_object_get(element, name, &value, nullptr);
    std::string result = value ? value : "";
    g_free(value);
    return result;
}
#if !defined(S7GST_HAVE_PIPEWIRE)
} // namespace
LiveTargets resolve_live_targets(std::string_view, std::string_view, std::string_view) {
    throw std::invalid_argument("GStreamer live duplex needs PipeWire support, absent from this build");
}
namespace {
#endif
const char* policy_name(XrunPolicy p) { return p == XrunPolicy::Fault ? "fault" : "warn"; }

std::string new_session() { return "gstreamer-" + boost::uuids::to_string(boost::uuids::random_generator{}()); }

struct DuplexSession {
    PlaybackStream* playback{};
};

// The finite source sample index is the session's software clock: the graph
// is paced only by captured frames, and playback takes them with backpressure.
// A live capture source carries its own device clock; pairing it with any
// playback clock needs GS-A2 same-clock evidence, so it is refused here.
class SessionCapture final : public Stream {
public:
    SessionCapture(std::unique_ptr<Stream> inner, std::shared_ptr<DuplexSession> session, bool live)
        : Stream(inner->descriptor()), inner_(std::move(inner)), session_(std::move(session)), live_(live) {}
    ~SessionCapture() override { stop(); }
    void cancel() noexcept override { Stream::cancel(); inner_->cancel(); }
private:
    Status do_start(Deadline deadline, std::stop_token stop) override {
        if (const auto status = inner_->start(deadline, stop); status != Status::Ok) return status;
        if (!live_ && static_cast<CaptureStream&>(*inner_).started_live())
            throw std::runtime_error("GStreamer duplex capture started live; a live source needs GS-A2 same-clock evidence");
        return Status::Ok;
    }
    void do_stop() noexcept override { inner_->stop(); }
    Transfer do_read(std::span<std::byte> b, std::size_t n, Deadline d, std::stop_token st) override {
        return inner_->read(b, n, d, st);
    }
    std::unique_ptr<Stream> inner_;
    std::shared_ptr<DuplexSession> session_;
    bool live_;
};

class SessionPlayback final : public Stream {
public:
    SessionPlayback(std::unique_ptr<Stream> inner, std::shared_ptr<DuplexSession> session)
        : Stream(inner->descriptor()), inner_(std::move(inner)), session_(std::move(session)) {
        session_->playback = &static_cast<PlaybackStream&>(*inner_);
    }
    ~SessionPlayback() override {
        stop();
        session_->playback = nullptr;
    }
    void cancel() noexcept override { Stream::cancel(); inner_->cancel(); }
private:
    Status do_start(Deadline deadline, std::stop_token stop) override { return inner_->start(deadline, stop); }
    void do_stop() noexcept override { inner_->stop(); }
    Transfer do_write(std::span<const std::byte> b, std::size_t n, Deadline d, std::stop_token st) override {
        return inner_->write(b, n, d, st);
    }
    std::uint64_t emergency_output_frames() const noexcept override { return inner_->emergency_output_frames(); }
    std::unique_ptr<Stream> inner_;
    std::shared_ptr<DuplexSession> session_;
};

class GstProvider final : public Provider, public DuplexProvider {
public:
    std::string_view id() const noexcept override { return "gstreamer"; }
    std::vector<DeviceInfo> devices() override {
        ensure_initialized();
        std::vector<DeviceInfo> result;
        for (const auto& name : allowed_factories(Media::Audio)) {
            auto* factory = gst_element_factory_find(name.c_str());
            if (!factory) continue;
            const char* klass = gst_element_factory_get_metadata(factory, GST_ELEMENT_METADATA_KLASS);
            const std::string k = klass ? klass : "";
            DeviceInfo info{"gstreamer", name, k, "installed element factory; not a device identity"};
            info.capture = k.find("Source") != std::string::npos ? Support::Supported : Support::Unknown;
            info.playback = k.find("Sink") != std::string::npos ? Support::Supported : Support::Unknown;
            result.push_back(std::move(info));
            gst_object_unref(factory);
        }
        return result;
    }
    std::unique_ptr<Stream> prepare(const Request& r) override {
        auto built = build(r, new_session());
        if (built.xrun) throw std::invalid_argument("GStreamer option xrun applies only to live duplex");
        return make_stream(std::move(built));
    }
    DuplexStreams prepare_duplex(const Request& capture, const Request& playback) override {
        if (capture.direction != Direction::Capture || playback.direction != Direction::Playback ||
            capture.rate != playback.rate || capture.device != playback.device)
            throw std::invalid_argument("GStreamer duplex requires one capture and one playback request on one device at one rate");
        if (!session_.expired()) throw std::logic_error("GStreamer duplex session already prepared");
        const auto session = new_session();
        auto in = build(capture, session);
        auto out = build(playback, session);
        if (in.live || std::ranges::find(in.factories, std::string("pipewiresrc")) != in.factories.end())
            return prepare_live(capture, playback, std::move(in), std::move(out));
        if (in.xrun || out.xrun) throw std::invalid_argument("GStreamer option xrun applies only to live duplex");
        const auto clock = "gstreamer-source-sample-index:" + session;
        in.descriptor.clock_id = out.descriptor.clock_id = clock;
        in.descriptor.backend_details["clock"] = out.descriptor.backend_details["clock"] =
            "finite source sample index (software clock); no physical clock is claimed";
        return make_session(make_stream(std::move(in)), make_stream(std::move(out)), false);
    }
    void set_frame_limit(std::uint64_t frames) override { playback().set_frame_limit(frames); }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        return playback().drain_playback(deadline, stop);
    }
private:
    static void bind_live_stream(GstElement* element, const std::string& group) {
        GstStructure* properties = nullptr;
        g_object_get(element, "stream-properties", &properties, nullptr);
        if (!properties) properties = gst_structure_new_empty("props");
        gst_structure_set(properties, "node.group", G_TYPE_STRING, group.c_str(),
                          "node.dont-move", G_TYPE_BOOLEAN, TRUE,
                          "node.dont-fallback", G_TYPE_BOOLEAN, TRUE,
                          "node.dont-reconnect", G_TYPE_BOOLEAN, TRUE,
                          "stream.dont-remix", G_TYPE_BOOLEAN, TRUE, nullptr);
        g_object_set(element, "stream-properties", properties, nullptr);
        gst_structure_free(properties);
    }

    // GS-A2: the one live profile is pipewiresrc and pipewiresink on the two
    // nodes of one PipeWire device that share one clock. Every refusal comes
    // before any stream connects; only the registry is read.
    DuplexStreams prepare_live(const Request& capture, const Request& playback, Built in, Built out) {
        if (in.factories != std::vector<std::string>{"pipewiresrc"} ||
            out.factories != std::vector<std::string>{"pipewiresink"})
            throw std::invalid_argument("GStreamer live duplex requires exactly one pipewiresrc as the capture pipeline "
                                        "and one pipewiresink as the playback pipeline");
        auto* src = find_factory(in.pipeline.get(), "pipewiresrc");
        auto* sink = find_factory(out.pipeline.get(), "pipewiresink");
        if (!string_property(src, "path").empty() || !string_property(sink, "path").empty())
            throw std::invalid_argument("GStreamer live duplex selects nodes by target-object, not the deprecated path");
        gboolean autoconnect = FALSE, resend = FALSE;
        gint keepalive = 0, slave = 0, mode = 0;
        g_object_get(src, "autoconnect", &autoconnect, "resend-last", &resend, "keepalive-time", &keepalive, nullptr);
        g_object_get(sink, "slave-method", &slave, "mode", &mode, nullptr);
        if (!autoconnect) throw std::invalid_argument("pipewiresrc autoconnect must stay true in live duplex");
        if (resend || keepalive)
            throw std::invalid_argument("pipewiresrc resend-last and keepalive-time repeat old audio; not permitted in live duplex");
        if (slave != 0)
            throw std::invalid_argument("pipewiresink slave-method must be none: resampling would hide a clock mismatch");
        if (mode != 0) throw std::invalid_argument("pipewiresink mode must be default in live duplex");
        if (playback.queue_frames < capture.block_frames)
            throw std::invalid_argument("GStreamer live duplex playback queue must hold one capture block");
        const auto targets = resolve_live_targets(capture.device, string_property(src, "target-object"),
                                                  string_property(sink, "target-object"));
        const auto group = "s7-gst-duplex-" + in.descriptor.session_id;
        bind_live_stream(src, group);
        bind_live_stream(sink, group);
        // Pacing comes from capture and the bounded queue; a clock-synced
        // sink would wait on sample-index timestamps instead.
        g_object_set(sink, "sync", FALSE, nullptr);
        const auto capture_policy = in.xrun.value_or(XrunPolicy::Warn);
        const auto playback_policy = out.xrun.value_or(XrunPolicy::Warn);
        const auto clock = "pipewire-clock:" + targets.clock;
        for (auto* d : {&in.descriptor, &out.descriptor}) {
            d->clock_id = clock;
            d->backend_details["clock"] = "PipeWire graph clock " + targets.clock + " shared by both nodes";
            d->backend_details["pipewire_capture_node"] = targets.capture_node;
            d->backend_details["pipewire_playback_node"] = targets.playback_node;
            d->resampling = Support::Unsupported;
            d->backend_details[std::string(s7::hardware::realtime::device_detail_key)] = "device";
        }
        in.descriptor.backend_details["xrun"] = policy_name(capture_policy);
        in.descriptor.backend_details["startup_silence_frames"] = std::to_string(playback.queue_frames);
        in.descriptor.backend_details["continuity_check"] =
            "buffer flags, clock-lost, and buffer timestamps against the frame count (32-buffer median windows)";
        out.descriptor.backend_details["xrun"] = policy_name(playback_policy);
        out.descriptor.backend_details["continuity_check"] =
            "sink-pad timing estimates possible playback gaps; actual device silence is unknown";
        auto shared = std::make_shared<LiveShared>();
        auto capture_stream = make_stream(std::move(in));
        static_cast<CaptureStream&>(*capture_stream).go_live(capture_policy, shared);
        auto playback_stream = make_stream(std::move(out));
        static_cast<PlaybackStream&>(*playback_stream).go_live(playback_policy, shared, sink);
        return make_session(std::move(capture_stream), std::move(playback_stream), true);
    }

    DuplexStreams make_session(std::unique_ptr<Stream> capture, std::unique_ptr<Stream> playback, bool live) {
        auto session = std::make_shared<DuplexSession>();
        DuplexStreams streams{std::make_unique<SessionCapture>(std::move(capture), session, live),
                              std::make_unique<SessionPlayback>(std::move(playback), session)};
        session_ = session;
        return streams;
    }
    PlaybackStream& playback() {
        const auto session = session_.lock();
        if (!session || !session->playback) throw std::logic_error("GStreamer duplex playback endpoint is not prepared");
        return *session->playback;
    }
    std::weak_ptr<DuplexSession> session_;
};
} // namespace

std::unique_ptr<s7::hardware::Provider> make_audio_provider() { return std::make_unique<GstProvider>(); }
} // namespace s7gst

extern "C" s7::hardware::Provider* s7_hardware_provider_v2(const char* backend) {
    if (!backend || std::string_view(backend) != "gstreamer") return nullptr;
    return s7gst::make_audio_provider().release();
}
