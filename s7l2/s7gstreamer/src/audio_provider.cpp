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
};
Options parse_options(const Request& r) {
    Options o;
    for (const auto& [key, value] : r.options) {
        if (key == "pipeline") o.pipeline = value;
        else if (key == "allow_conversion") {
            if (value != "true" && value != "false") throw std::invalid_argument("allow_conversion must be \"true\" or \"false\"");
            o.allow_conversion = value == "true";
        } else throw std::invalid_argument("unknown GStreamer audio option: " + key);
    }
    if (o.pipeline.empty()) throw std::invalid_argument("GStreamer audio endpoint requires option \"pipeline\"");
    return o;
}

// Starting a pipeline runs on a helper thread, because an element can block
// in its start: filesrc opening a FIFO waits until a writer opens it. At the
// deadline or on cancellation the provider wakes such a filesrc. A start that
// still has not returned is left on its helper thread, which stops the
// pipeline once the start returns; this stream then no longer touches it.
constexpr auto start_grace = std::chrono::milliseconds(200);
struct Started {
    Status status{Status::Ok};
    GstStateChangeReturn result{GST_STATE_CHANGE_SUCCESS};
    bool abandoned{};
};
Started start_playing(GstElement* pipeline, Deadline deadline, const std::function<bool()>& cancelled) {
    const auto fifos = fifo_sources(pipeline);
    std::shared_ptr<GstElement> held(GST_ELEMENT(gst_object_ref(pipeline)), ObjectUnref{});
    const auto outcome = call_with_deadline(
        [held] { return static_cast<int>(gst_element_set_state(held.get(), GST_STATE_PLAYING)); }, deadline, cancelled,
        [&fifos] { wake_fifo_readers(fifos); }, start_grace,
        [held](int) { gst_element_set_state(held.get(), GST_STATE_NULL); });
    if (outcome.end == CallEnd::Returned) return {Status::Ok, static_cast<GstStateChangeReturn>(outcome.result)};
    return {outcome.end == CallEnd::TimedOut ? Status::Timeout : Status::Cancelled, GST_STATE_CHANGE_FAILURE,
            outcome.abandoned};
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
        return Status::Ok;
    }
    void do_stop() noexcept override {
        pending_.reset();
        if (!abandoned_) gst_element_set_state(pipeline_.get(), GST_STATE_NULL);
    }

    Transfer do_read(std::span<std::byte> out, std::size_t frames, Deadline deadline, std::stop_token stop) override {
        while (!pending_) {
            if (cancelled() || stop.stop_requested()) return {0, Status::Cancelled};
            if (auto error = pending_error(pipeline_.get())) fail("capture", *error);
            if (Clock::now() >= deadline) return {0, Status::Timeout};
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
        if (received_ && GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DISCONT)) return Status::ContinuityLost;
        if (received_ && GST_BUFFER_OFFSET_IS_VALID(buffer) && next_offset_ != GST_BUFFER_OFFSET_NONE &&
            GST_BUFFER_OFFSET(buffer) != next_offset_) return Status::ContinuityLost;
        next_offset_ = GST_BUFFER_OFFSET_END_IS_VALID(buffer) ? GST_BUFFER_OFFSET_END(buffer) : GST_BUFFER_OFFSET_NONE;
        ++received_;
        return Status::Ok;
    }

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
        { GstAppSrcCallbacks none{}; gst_app_src_set_callbacks(src_, &none, nullptr, nullptr); }
    }
    void set_frame_limit(std::uint64_t frames) override {
        if (!frames || accepted_ > frames) throw std::invalid_argument("GStreamer playback frame limit precedes accepted frames");
        limit_ = frames;
    }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        if (state() != State::Running) return {Status::BackendError};
        if (limit_ && accepted_ != *limit_) return {Status::Underflow};
        if (!eos_sent_ && !send_eos()) return {Status::BackendError};
        while (true) {
            if (cancelled() || stop.stop_requested()) return {Status::Cancelled};
            if (Clock::now() >= deadline) return {Status::Timeout};
            const auto slice = std::min(deadline, Clock::now() + std::chrono::milliseconds(10));
            if (auto end = wait_end(pipeline_.get(), slice)) {
                if (end->first == BusEnd::Eos) return {}; // Downstream EOS after the valid tail.
                fail("playback", end->second);
            }
        }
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
        if (!prefill_.empty()) {
            const auto frames = prefill_.size() / frame_bytes_;
            if (push(prefill_.data(), frames, 0) != GST_FLOW_OK) throw std::runtime_error("GStreamer playback rejected prefill");
            prefill_.clear();
        }
        if (limit_ && accepted_ == *limit_ && !send_eos()) throw std::runtime_error("GStreamer playback rejected EOS");
        return Status::Ok;
    }
    void do_stop() noexcept override { if (!abandoned_) gst_element_set_state(pipeline_.get(), GST_STATE_NULL); }

    Transfer do_write(std::span<const std::byte> in, std::size_t frames, Deadline deadline, std::stop_token stop) override {
        if (limit_) frames = std::min<std::uint64_t>(frames, *limit_ - accepted_);
        if (!frames) return {0, Status::Overflow};
        if (state() == State::Prepared) {
            // Before activation the owned prefill holds frames; no pipeline state changes.
            const auto room = (prefill_.capacity() - prefill_.size()) / frame_bytes_;
            const auto count = std::min(frames, room);
            if (!count) return {0, Status::Overflow};
            prefill_.insert(prefill_.end(), in.begin(), in.begin() + static_cast<std::ptrdiff_t>(count * frame_bytes_));
            accepted_ += count;
            return {count, Status::Ok};
        }
        std::size_t room = 0;
        {
            std::unique_lock lock(mutex_);
            while (true) {
                if (cancelled() || stop.stop_requested()) return {0, Status::Cancelled};
                if (auto error = pending_error(pipeline_.get())) { lock.unlock(); fail("playback", *error); }
                const auto queued = gst_app_src_get_current_level_bytes(src_);
                room = queued < capacity_ ? (capacity_ - queued) / frame_bytes_ : 0;
                if (room) break;
                if (Clock::now() >= deadline) return {0, Status::Timeout};
                ready_.wait_until(lock, std::min(deadline, Clock::now() + std::chrono::milliseconds(2)));
            }
        }
        const auto count = std::min(frames, room);
        const auto first = accepted_;
        if (const auto flow = push(in.data(), count, first); flow != GST_FLOW_OK)
            return {0, flow == GST_FLOW_FLUSHING ? Status::Cancelled : Status::BackendError, 0, {}, flow};
        accepted_ += count;
        if (limit_ && accepted_ == *limit_ && !send_eos()) return {count, Status::BackendError};
        return {count, Status::Ok};
    }

    // Stamp output from the accepted sample position, not from a wall clock.
    GstFlowReturn push(const std::byte* data, std::size_t frames, std::uint64_t first) {
        const auto rate = descriptor().actual.rate.numerator;
        auto* buffer = gst_buffer_new_allocate(nullptr, frames * frame_bytes_, nullptr);
        if (!buffer) return GST_FLOW_ERROR;
        gst_buffer_fill(buffer, 0, data, frames * frame_bytes_);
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

    ElementPtr pipeline_;
    GstAppSrc* src_; // Owned by pipeline_.
    const std::size_t frame_bytes_, capacity_;
    std::vector<std::byte> prefill_;
    std::optional<std::uint64_t> limit_;
    std::uint64_t accepted_{};
    bool eos_sent_{};
    bool abandoned_{}; // The helper thread that is still starting the pipeline stops it.
    std::mutex mutex_;
    std::condition_variable ready_;
};

struct Built {
    Descriptor descriptor;
    ElementPtr pipeline;
    GstElement* endpoint{};
    CapsPtr caps;
    bool live{};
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
        return {std::move(descriptor), std::move(pipeline), sink, std::move(caps), live};
    }
    auto* src = gst_element_factory_make("appsrc", "s7_appsrc");
    if (!src) throw std::runtime_error("GStreamer appsrc unavailable");
    g_object_set(src, "caps", caps.get(), "format", GST_FORMAT_TIME, "is-live", FALSE, "block", FALSE,
                 "max-bytes", bytes, "emit-signals", FALSE, nullptr);
    auto pipeline = make_pipeline("s7-gstreamer-playback", std::move(fragment), {src}, role);
    return {std::move(descriptor), std::move(pipeline), src, std::move(caps), live};
}

std::unique_ptr<Stream> make_stream(Built b) {
    if (b.descriptor.actual.direction == Direction::Capture)
        return std::make_unique<CaptureStream>(std::move(b.descriptor), std::move(b.pipeline),
                                               GST_APP_SINK(b.endpoint), std::move(b.caps));
    return std::make_unique<PlaybackStream>(std::move(b.descriptor), std::move(b.pipeline), GST_APP_SRC(b.endpoint));
}

std::string new_session() { return "gstreamer-" + boost::uuids::to_string(boost::uuids::random_generator{}()); }

// The finite source sample index is the session's software clock: the graph
// is paced only by captured frames, and playback takes them with backpressure.
// A live capture source carries its own device clock; pairing it with any
// playback clock needs GS-A2 same-clock evidence, so it is refused here.
class SessionCapture final : public Stream {
public:
    SessionCapture(std::unique_ptr<Stream> inner) : Stream(inner->descriptor()), inner_(std::move(inner)) {}
    ~SessionCapture() override { stop(); }
    void cancel() noexcept override { Stream::cancel(); inner_->cancel(); }
private:
    Status do_start(Deadline deadline, std::stop_token stop) override {
        if (const auto status = inner_->start(deadline, stop); status != Status::Ok) return status;
        if (static_cast<CaptureStream&>(*inner_).started_live())
            throw std::runtime_error("GStreamer duplex capture started live; a live source needs GS-A2 same-clock evidence");
        return Status::Ok;
    }
    void do_stop() noexcept override { inner_->stop(); }
    Transfer do_read(std::span<std::byte> b, std::size_t n, Deadline d, std::stop_token st) override {
        return inner_->read(b, n, d, st);
    }
    std::unique_ptr<Stream> inner_;
};

class SessionPlayback final : public Stream {
public:
    SessionPlayback(std::unique_ptr<Stream> inner, std::shared_ptr<PlaybackStream*> link)
        : Stream(inner->descriptor()), inner_(std::move(inner)), link_(std::move(link)) {
        *link_ = &static_cast<PlaybackStream&>(*inner_);
    }
    ~SessionPlayback() override {
        stop();
        *link_ = nullptr;
    }
    void cancel() noexcept override { Stream::cancel(); inner_->cancel(); }
private:
    Status do_start(Deadline deadline, std::stop_token stop) override { return inner_->start(deadline, stop); }
    void do_stop() noexcept override { inner_->stop(); }
    Transfer do_write(std::span<const std::byte> b, std::size_t n, Deadline d, std::stop_token st) override {
        return inner_->write(b, n, d, st);
    }
    std::unique_ptr<Stream> inner_;
    std::shared_ptr<PlaybackStream*> link_;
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
    std::unique_ptr<Stream> prepare(const Request& r) override { return make_stream(build(r, new_session())); }
    DuplexStreams prepare_duplex(const Request& capture, const Request& playback) override {
        if (capture.direction != Direction::Capture || playback.direction != Direction::Playback ||
            capture.rate != playback.rate || capture.device != playback.device)
            throw std::invalid_argument("GStreamer duplex requires one capture and one playback request on one device at one rate");
        const auto session = new_session();
        auto in = build(capture, session);
        auto out = build(playback, session);
        if (in.live)
            throw std::invalid_argument("GStreamer duplex with a live capture source awaits GS-A2 same-clock evidence");
        const auto clock = "gstreamer-source-sample-index:" + session;
        in.descriptor.clock_id = out.descriptor.clock_id = clock;
        in.descriptor.backend_details["clock"] = out.descriptor.backend_details["clock"] =
            "finite source sample index (software clock); no physical clock is claimed";
        link_ = std::make_shared<PlaybackStream*>(nullptr);
        return {std::make_unique<SessionCapture>(make_stream(std::move(in))),
                std::make_unique<SessionPlayback>(make_stream(std::move(out)), link_)};
    }
    void set_frame_limit(std::uint64_t frames) override { playback().set_frame_limit(frames); }
    DrainResult drain_playback(Deadline deadline, std::stop_token stop) override {
        return playback().drain_playback(deadline, stop);
    }
private:
    PlaybackStream& playback() {
        if (!link_ || !*link_) throw std::logic_error("GStreamer duplex playback endpoint is not prepared");
        return **link_;
    }
    std::shared_ptr<PlaybackStream*> link_;
};
} // namespace

std::unique_ptr<s7::hardware::Provider> make_audio_provider() { return std::make_unique<GstProvider>(); }
} // namespace s7gst

extern "C" s7::hardware::Provider* s7_hardware_provider_v2(const char* backend) {
    if (!backend || std::string_view(backend) != "gstreamer") return nullptr;
    return s7gst::make_audio_provider().release();
}
