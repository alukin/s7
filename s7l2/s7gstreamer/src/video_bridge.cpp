// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "video_bridge.hpp"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>

#include <cstring>
#include <stdexcept>

namespace s7gst {
namespace {
using Clock = std::chrono::steady_clock;

int checked_int(std::uint64_t value, const char* what) {
    if (value > static_cast<std::uint64_t>(G_MAXINT)) throw std::invalid_argument(std::string(what) + " exceeds GStreamer range");
    return static_cast<int>(value);
}

[[noreturn]] void fail(const char* endpoint, const BusError& error) {
    throw std::runtime_error(std::string("GStreamer video ") + endpoint + (negotiation_failure(error) ? " unsupported: " : " error: ") +
                             error.text);
}

// Ask upstream to attach GstVideoMeta so padded strides and plane offsets
// arrive as produced instead of being copied to a default layout.
GstPadProbeReturn accept_video_meta(GstPad*, GstPadProbeInfo* info, gpointer) {
    auto* query = GST_PAD_PROBE_INFO_QUERY(info);
    if (query && GST_QUERY_TYPE(query) == GST_QUERY_ALLOCATION)
        gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, nullptr);
    return GST_PAD_PROBE_OK;
}

// Sets `abandoned` when the start is left to its helper thread, which then
// stops the pipeline. Any outcome but a started pipeline throws.
void start_checked(GstElement* pipeline, const char* endpoint, Clock::time_point deadline,
                   const std::atomic<bool>* cancel, bool& abandoned) {
    const auto started = start_pipeline(pipeline, deadline,
                                        [cancel] { return cancel && cancel->load(std::memory_order_acquire); });
    abandoned = started.abandoned;
    if (started.end == CallEnd::Cancelled) throw Cancelled();
    if (started.end == CallEnd::TimedOut)
        throw std::runtime_error(std::string("GStreamer video ") + endpoint + " pipeline did not start before the deadline");
    if (started.result == GST_STATE_CHANGE_FAILURE) {
        if (auto error = pending_error(pipeline)) fail(endpoint, *error);
        throw std::runtime_error(std::string("GStreamer video ") + endpoint + " pipeline failed to start");
    }
}
} // namespace

CapsPtr packed_caps(const s7video::PackedLayout& layout, s7::Rate rate) {
    static_cast<void>(layout.frame_bytes()); // Validates geometry and stride.
    const bool rgb = layout.format == s7::PackedPixelFormat::RGB24;
    return CapsPtr(gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, rgb ? "RGB" : "YUY2",
                                       "width", G_TYPE_INT, checked_int(layout.width, "video width"),
                                       "height", G_TYPE_INT, checked_int(layout.height, "video height"),
                                       "framerate", GST_TYPE_FRACTION, checked_int(rate.numerator, "frame rate"),
                                       checked_int(rate.denominator, "frame rate"), nullptr));
}

GstPackedFrameReader::GstPackedFrameReader(Fragment fragment, s7video::PackedLayout model, s7::Rate rate, Options options)
    : caps_(packed_caps(model, rate)), model_(model), rate_(rate), options_(options) {
    if (!options_.frames || options_.timeout.count() <= 0) throw std::invalid_argument("video reader needs frames and a timeout");
    auto* filter = gst_element_factory_make("capsfilter", "s7_caps");
    auto* sink = gst_element_factory_make("appsink", "s7_appsink");
    if (!filter || !sink) throw std::runtime_error("GStreamer app elements unavailable");
    g_object_set(filter, "caps", caps_.get(), nullptr);
    gst_app_sink_set_caps(GST_APP_SINK(sink), caps_.get());
    // Two queued frames bound memory; upstream blocks (no drop policy).
    g_object_set(sink, "sync", FALSE, "max-buffers", 2u, "drop", FALSE, "enable-last-sample", FALSE,
                 "emit-signals", FALSE, nullptr);
    PadPtr pad(gst_element_get_static_pad(sink, "sink"));
    gst_pad_add_probe(pad.get(), GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, accept_video_meta, nullptr, nullptr);
    sink_ = GST_APP_SINK(sink);
    filter_ = filter;
    live_ = fragment.live;
    eos_ = std::make_unique<AppSinkEos>(sink);
    pipeline_ = make_pipeline("s7-gstreamer-video-input", std::move(fragment), {filter, sink}, Role::Source);
    // A live source is a device or a live stream: its threads ask for
    // real-time priority, as every hardware path does (s7/realtime.hpp).
    if (live_) priority_ = std::make_unique<StreamingPriority>(pipeline_.get(), "GStreamer live video input");
}

GstPackedFrameReader::~GstPackedFrameReader() { stop(); }
void GstPackedFrameReader::start(Clock::time_point deadline) {
    start_checked(pipeline_.get(), "input", deadline, options_.cancel, abandoned_);
    if (priority_) priority_->promote_pipewire_threads();
}
void GstPackedFrameReader::stop() noexcept {
    if (pipeline_ && !abandoned_ && !stop_pipeline(pipeline_.get())) abandoned_ = true;
}

std::optional<GstClockTime> GstPackedFrameReader::running_time() const {
    auto* clock = gst_element_get_clock(pipeline_.get());
    if (!clock) return std::nullopt;
    const auto now = gst_clock_get_time(clock);
    gst_object_unref(clock);
    const auto base = gst_element_get_base_time(pipeline_.get());
    if (!GST_CLOCK_TIME_IS_VALID(now) || !GST_CLOCK_TIME_IS_VALID(base) || now < base) return std::nullopt;
    return now - base;
}

void GstPackedFrameReader::admit(GstSample* sample) {
    auto* caps = gst_sample_get_caps(sample);
    if (!caps || !gst_caps_is_fixed(caps) || !gst_caps_is_subset(caps, caps_.get()))
        throw std::runtime_error("GStreamer video caps differ from the model: " + caps_string(caps));
    if (negotiated_ && !gst_caps_is_equal(caps, negotiated_.get()))
        throw std::runtime_error("GStreamer video caps renegotiated during the run: " + caps_string(caps));
    if (!negotiated_) {
        GstVideoInfo info;
        if (!gst_video_info_from_caps(&info, caps)) throw std::runtime_error("GStreamer video caps are not raw video");
        const auto range = GST_VIDEO_INFO_COLORIMETRY(&info).range;
        if (model_.format == s7::PackedPixelFormat::Yuy2Limited && range != GST_VIDEO_COLOR_RANGE_16_235)
            throw std::runtime_error("YUY2 input must declare limited (16-235) range; caps: " + caps_string(caps));
        if (model_.format == s7::PackedPixelFormat::RGB24 && range == GST_VIDEO_COLOR_RANGE_16_235)
            throw std::runtime_error("RGB24 input must not be limited range; caps: " + caps_string(caps));
        if (GST_VIDEO_INFO_IS_INTERLACED(&info)) throw std::runtime_error("Interlaced video is not supported");
        negotiated_.reset(gst_caps_ref(caps));
        stats_.caps = caps_string(caps);
        // The appsink does not sync, so ask upstream of the S7 capsfilter for the source's latency.
        GstQuery* query = gst_query_new_latency();
        gboolean live = FALSE;
        GstClockTime min = GST_CLOCK_TIME_NONE, max = GST_CLOCK_TIME_NONE;
        PadPtr pad(gst_element_get_static_pad(filter_, "sink"));
        if (pad && gst_pad_peer_query(pad.get(), query)) {
            gst_query_parse_latency(query, &live, &min, &max);
            if (live && GST_CLOCK_TIME_IS_VALID(min)) stats_.reported_latency = min;
        }
        gst_query_unref(query);
        stats_.live = live_ || live;
        if (stats_.live) stats_.admit_age_ns.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(options_.frames, 1u << 20)));
    }
}

s7video::FramePosition GstPackedFrameReader::read(std::span<std::byte> destination) {
    if (destination.size() != model_.frame_bytes()) throw std::logic_error("Packed video buffer size mismatch");
    if (stats_.frames == options_.frames) throw std::runtime_error("GStreamer video read past the requested frames");
    const auto deadline = Clock::now() + options_.timeout;
    SamplePtr sample;
    while (!sample) {
        if (auto error = pending_error(pipeline_.get())) fail("input", *error);
        if (Clock::now() >= deadline)
            throw std::runtime_error("GStreamer video source stalled: no frame within " +
                                     std::to_string(options_.timeout.count()) + " ms after " +
                                     std::to_string(stats_.frames) + " frames");
        if (options_.cancel && options_.cancel->load(std::memory_order_acquire)) throw Cancelled();
        const bool ended = eos_->reached(); // Read before pulling: queued samples precede EOS.
        const auto slice = std::min(deadline, Clock::now() + std::chrono::milliseconds(20));
        sample.reset(gst_app_sink_try_pull_sample(sink_, ended ? 0 : timeout_until(slice)));
        if (!sample && ended) {
            if (auto error = pending_error(pipeline_.get())) fail("input", *error);
            throw std::runtime_error("GStreamer video source ended after " + std::to_string(stats_.frames) + " of " +
                                     std::to_string(options_.frames) + " frames");
        }
    }
    admit(sample.get());
    auto* buffer = gst_sample_get_buffer(sample.get());
    GstVideoInfo info;
    gst_video_info_from_caps(&info, negotiated_.get());
    GstVideoFrame frame;
    // Maps using GstVideoMeta when present; fails when the payload cannot
    // hold the declared plane.
    if (!buffer || !gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ))
        throw std::runtime_error("Truncated or unmappable GStreamer video plane at frame " + std::to_string(stats_.frames));
    const auto row_bytes = static_cast<std::size_t>(model_.width) * (model_.format == s7::PackedPixelFormat::RGB24 ? 3 : 2);
    const auto stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
    const auto offset = GST_VIDEO_FRAME_PLANE_OFFSET(&frame, 0);
    const bool valid = GST_VIDEO_FRAME_N_PLANES(&frame) == 1 && stride > 0 && static_cast<std::size_t>(stride) >= row_bytes &&
                       GST_VIDEO_FRAME_WIDTH(&frame) == model_.width && GST_VIDEO_FRAME_HEIGHT(&frame) == model_.height &&
                       offset + static_cast<std::size_t>(stride) * (model_.height - 1) + row_bytes <= gst_buffer_get_size(buffer);
    if (valid) {
        const auto* plane = static_cast<const std::byte*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0));
        for (std::int64_t y = 0; y < model_.height; ++y) {
            auto* row = destination.data() + y * model_.stride;
            std::memcpy(row, plane + y * stride, row_bytes);
            std::memset(row + row_bytes, 0, static_cast<std::size_t>(model_.stride) - row_bytes);
        }
    }
    gst_video_frame_unmap(&frame); // Release the map before the sample.
    if (!valid) throw std::runtime_error("GStreamer video plane geometry, stride or payload is invalid at frame " +
                                         std::to_string(stats_.frames));

    // Sequence: the buffer offset when the source counts frames in it
    // (offset_end = offset + 1), else arrival order. Some parsers count bytes,
    // so continuity compares offset with the previous offset_end, whatever
    // the unit. A flagged discontinuity or a gap is reported, never hidden.
    bool discontinuity = stats_.frames && GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DISCONT);
    std::uint64_t sequence = sequence_;
    if (GST_BUFFER_OFFSET_IS_VALID(buffer) && GST_BUFFER_OFFSET_END_IS_VALID(buffer)) {
        if (stats_.frames && next_offset_ != GST_BUFFER_OFFSET_NONE && GST_BUFFER_OFFSET(buffer) != next_offset_)
            discontinuity = true;
        next_offset_ = GST_BUFFER_OFFSET_END(buffer);
        if (GST_BUFFER_OFFSET_END(buffer) - GST_BUFFER_OFFSET(buffer) == 1) {
            sequence = GST_BUFFER_OFFSET(buffer);
            if (stats_.frames && sequence < sequence_) throw std::runtime_error("GStreamer video sequence moved backwards");
            ++stats_.source_sequence_frames;
        }
    } else {
        next_offset_ = GST_BUFFER_OFFSET_NONE;
    }
    sequence_ = sequence + 1;
    s7::ArrayMediaTiming timing{{}, discontinuity};
    if (GST_BUFFER_PTS_IS_VALID(buffer)) {
        const auto pts = GST_BUFFER_PTS(buffer);
        timing.presentation_time = s7::MediaPresentationTime{static_cast<std::int64_t>(pts), {1'000'000'000, 1}};
        if (!stats_.first_pts) stats_.first_pts = pts;
        stats_.last_pts = pts;
        if (stats_.live)
            if (const auto now = running_time())
                stats_.admit_age_ns.push_back(static_cast<std::int64_t>(*now) - static_cast<std::int64_t>(pts));
    }
    if (!stats_.frames) stats_.first_sequence = sequence;
    stats_.last_sequence = sequence;
    stats_.row_stride = stride;
    stats_.plane_offset = static_cast<std::int64_t>(offset);
    stats_.discontinuities += discontinuity;
    ++stats_.frames;
    return {{options_.stream_id, 1, sequence}, timing, stats_.frames == options_.frames};
}

GstGrayFrameWriter::GstGrayFrameWriter(Fragment fragment, std::int64_t width, std::int64_t height, s7::Rate rate,
                                       std::size_t queue_frames)
    : width_(width), height_(height), queue_frames_(queue_frames) {
    if (width < 1 || height < 1 || !queue_frames) throw std::invalid_argument("Gray output needs a positive geometry and queue");
    caps_.reset(gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "GRAY8",
                                    "width", G_TYPE_INT, checked_int(width, "output width"),
                                    "height", G_TYPE_INT, checked_int(height, "output height"),
                                    "framerate", GST_TYPE_FRACTION, checked_int(rate.numerator, "frame rate"),
                                    checked_int(rate.denominator, "frame rate"), nullptr));
    GstVideoInfo info;
    if (!gst_video_info_from_caps(&info, caps_.get())) throw std::runtime_error("Invalid GRAY8 output caps");
    stride_ = GST_VIDEO_INFO_PLANE_STRIDE(&info, 0);
    size_ = GST_VIDEO_INFO_SIZE(&info);
    auto* src = gst_element_factory_make("appsrc", "s7_appsrc");
    if (!src) throw std::runtime_error("GStreamer appsrc unavailable");
    g_object_set(src, "caps", caps_.get(), "format", GST_FORMAT_TIME, "is-live", FALSE, "block", FALSE,
                 "max-buffers", static_cast<guint64>(queue_frames), "emit-signals", FALSE, nullptr);
    src_ = GST_APP_SRC(src);
    GstAppSrcCallbacks callbacks{};
    callbacks.need_data = [](GstAppSrc*, guint, gpointer self) {
        auto& writer = *static_cast<GstGrayFrameWriter*>(self);
        { std::lock_guard lock(writer.mutex_); }
        writer.ready_.notify_all();
    };
    gst_app_src_set_callbacks(src_, &callbacks, this, nullptr);
    pipeline_ = make_pipeline("s7-gstreamer-video-output", std::move(fragment), {src}, Role::Sink);
}

GstGrayFrameWriter::~GstGrayFrameWriter() {
    stop();
    if (src_) { GstAppSrcCallbacks none{}; gst_app_src_set_callbacks(src_, &none, nullptr, nullptr); }
}
void GstGrayFrameWriter::start(Clock::time_point deadline, const std::atomic<bool>* cancel) {
    start_checked(pipeline_.get(), "output", deadline, cancel, abandoned_);
}
void GstGrayFrameWriter::stop() noexcept {
    if (pipeline_ && !abandoned_ && !stop_pipeline(pipeline_.get())) abandoned_ = true;
}

void GstGrayFrameWriter::write(std::span<const std::uint8_t> compact, const std::optional<s7::ArraySourceOccurrence>& origin,
                               const std::optional<s7::ArrayMediaTiming>& timing, Clock::time_point deadline,
                               const std::atomic<bool>* cancel) {
    if (compact.size() != static_cast<std::size_t>(width_ * height_)) throw std::logic_error("Gray8 frame size mismatch");
    {
        std::unique_lock lock(mutex_);
        while (gst_app_src_get_current_level_buffers(src_) >= queue_frames_) {
            if (auto error = pending_error(pipeline_.get())) { lock.unlock(); fail("output", *error); }
            if (cancel && cancel->load(std::memory_order_acquire)) throw Cancelled();
            if (Clock::now() >= deadline) throw std::runtime_error("GStreamer video output stalled: queue full at deadline");
            ready_.wait_until(lock, std::min(deadline, Clock::now() + std::chrono::milliseconds(2)));
        }
    }
    if (auto error = pending_error(pipeline_.get())) fail("output", *error);
    auto* buffer = gst_buffer_new_allocate(nullptr, size_, nullptr);
    if (!buffer) throw std::runtime_error("GStreamer output buffer allocation failed");
    GstMapInfo map;
    if (!gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
        gst_buffer_unref(buffer);
        throw std::runtime_error("GStreamer output buffer map failed");
    }
    std::memset(map.data, 0, map.size); // Destination row padding is explicit zero.
    for (std::int64_t y = 0; y < height_; ++y)
        std::memcpy(map.data + y * stride_, compact.data() + y * width_, static_cast<std::size_t>(width_));
    gst_buffer_unmap(buffer, &map);
    if (origin) {
        GST_BUFFER_OFFSET(buffer) = origin->sequence;
        GST_BUFFER_OFFSET_END(buffer) = origin->sequence + 1;
    }
    if (timing && timing->discontinuity_before) GST_BUFFER_FLAG_SET(buffer, GST_BUFFER_FLAG_DISCONT);
    if (timing && timing->presentation_time && timing->presentation_time->ticks >= 0) {
        const auto& t = *timing->presentation_time;
        GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(static_cast<guint64>(t.ticks), GST_SECOND * t.ticks_per_second.denominator,
                                                       t.ticks_per_second.numerator);
    }
    if (const auto flow = gst_app_src_push_buffer(src_, buffer); flow != GST_FLOW_OK)
        throw std::runtime_error(std::string("GStreamer video output refused a frame: ") + gst_flow_get_name(flow));
}

void GstGrayFrameWriter::finish(Clock::time_point deadline) {
    if (gst_app_src_end_of_stream(src_) != GST_FLOW_OK) throw std::runtime_error("GStreamer video output refused EOS");
    const auto end = wait_end(pipeline_.get(), deadline);
    if (!end) throw std::runtime_error("GStreamer video output did not drain before the deadline");
    if (end->first == BusEnd::Error) fail("output", end->second);
}

} // namespace s7gst
