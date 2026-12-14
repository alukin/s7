// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include "gst_common.hpp"
#include "realtime_threads.hpp"

#include <s7video/packed_frame.hpp>

#include <atomic>
#include <condition_variable>
#include <mutex>

typedef struct _GstAppSink GstAppSink;
typedef struct _GstAppSrc GstAppSrc;

namespace s7gst {

struct VideoReaderStats {
    std::uint64_t frames{}, discontinuities{};
    std::string caps;
    std::int64_t row_stride{}, plane_offset{};
    std::optional<GstClockTime> first_pts, last_pts;
    std::uint64_t first_sequence{}, last_sequence{};
    std::uint64_t source_sequence_frames{};
    // Live sources stamp PTS in pipeline running time (v4l2src: the driver's
    // capture time), so running time minus PTS is the age of a frame.
    bool live{};
    std::optional<GstClockTime> reported_latency; // The pipeline's LATENCY query minimum.
    std::vector<std::int64_t> admit_age_ns;       // Frame age when S7 takes it, live sources only.
};

// GS-V1 input bridge: `<fragment> ! capsfilter ! appsink` delivering one
// packed RGB24 or limited-range YUY2 plane per graph step. Each read copies
// the complete rows of the mapped frame, using the buffer's actual offset
// and stride, into the model's owned layout; model padding is zeroed. The
// mapping is released before the sample. PTS stays separate from the graph
// step: it is copied as media timing in nanoseconds, never relabelled.
class GstPackedFrameReader final : public s7video::PackedFrameReader {
public:
    struct Options {
        std::uint64_t stream_id{1}, frames{};
        std::chrono::milliseconds timeout{1000};
        const std::atomic<bool>* cancel{}; // Checked at least every 20 ms while waiting.
    };
    GstPackedFrameReader(Fragment, s7video::PackedLayout model, s7::Rate rate, Options);
    ~GstPackedFrameReader() override;
    const s7video::PackedLayout& layout() const override { return model_; }
    s7::Rate rate() const override { return rate_; }
    s7video::FramePosition read(std::span<std::byte> destination) override;
    // Starts by `deadline`; throws Cancelled when options.cancel is set first.
    void start(std::chrono::steady_clock::time_point deadline);
    void stop() noexcept; // Bounded: see stop_pipeline.
    const VideoReaderStats& stats() const noexcept { return stats_; }
    // Running time of the input pipeline now, or empty without a clock.
    std::optional<GstClockTime> running_time() const;
    GstElement* pipeline() const noexcept { return pipeline_.get(); }

private:
    void admit(GstSample*);
    ElementPtr pipeline_;
    GstAppSink* sink_{};
    GstElement* filter_{}; // Owned by the pipeline.
    bool live_{};          // The fragment contains a live source.
    bool abandoned_{};     // A helper thread still starting or stopping the pipeline owns its state.
    std::unique_ptr<AppSinkEos> eos_;
    std::unique_ptr<StreamingPriority> priority_; // Live input only.
    CapsPtr caps_, negotiated_;
    const s7video::PackedLayout model_;
    const s7::Rate rate_;
    const Options options_;
    VideoReaderStats stats_;
    std::uint64_t sequence_{};
    guint64 next_offset_{GST_BUFFER_OFFSET_NONE};
};

// A frame wait ended because the host asked to cancel.
struct Cancelled : std::runtime_error {
    Cancelled() : std::runtime_error("cancelled") {}
};

// GS-V1 output bridge: `appsrc ! <fragment>` with compact Gray8 frames from
// the graph, written into GStreamer's GRAY8 layout with row padding zeroed.
class GstGrayFrameWriter final {
public:
    GstGrayFrameWriter(Fragment, std::int64_t width, std::int64_t height, s7::Rate rate, std::size_t queue_frames);
    ~GstGrayFrameWriter();
    // Starts by `deadline`; throws Cancelled when `cancel` is set first.
    void start(std::chrono::steady_clock::time_point deadline, const std::atomic<bool>* cancel = nullptr);
    void stop() noexcept; // Bounded: see stop_pipeline.
    void write(std::span<const std::uint8_t> compact, const std::optional<s7::ArraySourceOccurrence>&,
               const std::optional<s7::ArrayMediaTiming>&, std::chrono::steady_clock::time_point deadline,
               const std::atomic<bool>* cancel = nullptr);
    void finish(std::chrono::steady_clock::time_point deadline); // EOS, then wait for downstream EOS.
    std::string caps() const { return caps_string(caps_.get()); }
    std::int64_t row_stride() const noexcept { return stride_; }

private:
    ElementPtr pipeline_;
    GstAppSrc* src_{};
    CapsPtr caps_;
    std::int64_t width_, height_, stride_{};
    std::size_t size_{}, queue_frames_;
    bool abandoned_{}; // A helper thread still starting or stopping the pipeline owns its state.
    std::mutex mutex_;
    std::condition_variable ready_;
};

CapsPtr packed_caps(const s7video::PackedLayout&, s7::Rate);

} // namespace s7gst
