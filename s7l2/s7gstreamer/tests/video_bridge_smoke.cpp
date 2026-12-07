// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// GS-V1 bridge checks driven by an application source, so buffers can carry
// metadata, gaps and faults that file fixtures cannot express.
#include "video_bridge.hpp"

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/video/video.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <thread>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace s7gst;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error("check failed: " + what);
}
template <class F>
std::string error_of(F&& f) {
    try { f(); } catch (const std::exception& e) { return e.what(); }
    return {};
}

// A test-only fragment: one app element ghosted as the fragment's pad.
Fragment app_fragment(const char* factory, const char* pad, GstElement** element) {
    ensure_initialized();
    auto* bin = gst_bin_new(nullptr);
    *element = gst_element_factory_make(factory, nullptr);
    gst_bin_add(GST_BIN(bin), *element);
    PadPtr target(gst_element_get_static_pad(*element, pad));
    gst_element_add_pad(bin, gst_ghost_pad_new(pad, target.get()));
    return {ElementPtr(GST_ELEMENT(gst_object_ref_sink(bin))), {factory}, {}, false};
}

constexpr s7video::PackedLayout rgb{s7::PackedPixelFormat::RGB24, 5, 3, 16};

GstCaps* rgb_caps(const char* extra = "") {
    return gst_caps_from_string((std::string("video/x-raw,format=RGB,width=5,height=3,framerate=25/1") + extra).c_str());
}

std::uint8_t pixel(int n, int x, int y, int c) { return static_cast<std::uint8_t>((31 * x + 17 * y + 7 * c + 53 * n) % 256); }

// Padded frame (stride 20, plane offset 4) described by GstVideoMeta.
GstBuffer* padded_frame(int n, guint64 offset, bool discont) {
    constexpr int stride = 20, origin = 4;
    auto* buffer = gst_buffer_new_allocate(nullptr, origin + stride * 3, nullptr);
    GstMapInfo map;
    gst_buffer_map(buffer, &map, GST_MAP_WRITE);
    std::memset(map.data, 0xEE, map.size);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 5; ++x)
            for (int c = 0; c < 3; ++c) map.data[origin + y * stride + 3 * x + c] = pixel(n, x, y, c);
    gst_buffer_unmap(buffer, &map);
    gsize offsets[GST_VIDEO_MAX_PLANES] = {origin};
    gint strides[GST_VIDEO_MAX_PLANES] = {stride};
    gst_buffer_add_video_meta_full(buffer, GST_VIDEO_FRAME_FLAG_NONE, GST_VIDEO_FORMAT_RGB, 5, 3, 1, offsets, strides);
    GST_BUFFER_OFFSET(buffer) = offset;
    if (offset != GST_BUFFER_OFFSET_NONE) GST_BUFFER_OFFSET_END(buffer) = offset + 1;
    GST_BUFFER_PTS(buffer) = offset * 40 * GST_MSECOND;
    if (discont) GST_BUFFER_FLAG_SET(buffer, GST_BUFFER_FLAG_DISCONT);
    return buffer;
}

struct Input {
    GstElement* src{};
    std::unique_ptr<GstPackedFrameReader> reader;
    Input(GstCaps* caps, std::uint64_t frames, s7video::PackedLayout layout = rgb) {
        auto fragment = app_fragment("appsrc", "src", &src);
        g_object_set(src, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
        gst_caps_unref(caps);
        reader = std::make_unique<GstPackedFrameReader>(std::move(fragment), layout, s7::Rate{25, 1},
                                                        GstPackedFrameReader::Options{7, frames, 300ms});
        reader->start(Clock::now() + 1s);
    }
    void push(GstBuffer* b) { require(gst_app_src_push_buffer(GST_APP_SRC(src), b) == GST_FLOW_OK, "push"); }
};

void padded_sequence() {
    Input in(rgb_caps(), 3);
    in.push(padded_frame(0, 10, false));
    in.push(padded_frame(1, 11, false));
    in.push(padded_frame(2, 13, false)); // Offset gap without a DISCONT flag.
    std::vector<std::byte> frame(rgb.frame_bytes());
    for (int n = 0; n < 3; ++n) {
        const auto position = in.reader->read(frame);
        for (int y = 0; y < 3; ++y) {
            for (int x = 0; x < 5; ++x)
                for (int c = 0; c < 3; ++c)
                    require(std::to_integer<int>(frame[16 * y + 3 * x + c]) == pixel(n, x, y, c), "row copied from meta stride");
            require(frame[16 * y + 15] == std::byte{0}, "model row padding zeroed");
        }
        const auto expected = std::array<std::uint64_t, 3>{10, 11, 13}[n];
        require(position.origin == s7::ArraySourceOccurrence{7, 1, expected}, "sequence from buffer offset");
        require(position.timing.discontinuity_before == (n == 2), "offset gap reported as discontinuity");
        require(position.timing.presentation_time == s7::MediaPresentationTime{static_cast<std::int64_t>(expected * 40'000'000),
                                                                               {1'000'000'000, 1}}, "PTS in nanoseconds");
        require(position.last == (n == 2), "last requested frame flagged");
    }
    const auto& s = in.reader->stats();
    require(s.frames == 3 && s.discontinuities == 1 && s.row_stride == 20 && s.plane_offset == 4, "reader statistics");
    require(!error_of([&] { in.reader->read(frame); }).empty(), "read past the requested frames refused");
}

void flagged_discontinuity() {
    Input in(rgb_caps(), 2);
    in.push(padded_frame(0, GST_BUFFER_OFFSET_NONE, false));
    in.push(padded_frame(1, GST_BUFFER_OFFSET_NONE, true));
    std::vector<std::byte> frame(rgb.frame_bytes());
    const auto first = in.reader->read(frame);
    const auto second = in.reader->read(frame);
    require(first.origin.sequence == 0 && second.origin.sequence == 1, "arrival order without offsets");
    require(!first.timing.discontinuity_before && second.timing.discontinuity_before, "DISCONT flag reported");
}

void faults() {
    std::vector<std::byte> frame(rgb.frame_bytes());
    {
        Input in(rgb_caps(), 2);
        in.push(gst_buffer_new_allocate(nullptr, 30, nullptr)); // Smaller than one 5x3 RGB plane.
        require(error_of([&] { in.reader->read(frame); }).find("Truncated") != std::string::npos, "truncated plane");
    }
    {
        Input in(rgb_caps(), 2);
        const auto begin = Clock::now();
        require(error_of([&] { in.reader->read(frame); }).find("stalled") != std::string::npos, "stalled source");
        require(Clock::now() - begin < 2s, "stall bounded by the worker wait");
    }
    {
        Input in(rgb_caps(), 3);
        in.push(padded_frame(0, 0, false));
        gst_app_src_end_of_stream(GST_APP_SRC(in.src));
        in.reader->read(frame);
        require(error_of([&] { in.reader->read(frame); }).find("ended after 1 of 3") != std::string::npos, "early EOS");
    }
    {
        Input in(rgb_caps(",pixel-aspect-ratio=1/1"), 2);
        in.push(padded_frame(0, 0, false));
        in.reader->read(frame);
        auto* changed = rgb_caps(",pixel-aspect-ratio=2/1");
        g_object_set(in.src, "caps", changed, nullptr);
        gst_caps_unref(changed);
        in.push(padded_frame(1, 1, false));
        require(error_of([&] { in.reader->read(frame); }).find("renegotiated") != std::string::npos, "caps renegotiation");
    }
    {
        Input in(rgb_caps(",width=6"), 1);
        GstBuffer* b = gst_buffer_new_allocate(nullptr, 6 * 3 * 3 + 6, nullptr);
        gst_app_src_push_buffer(GST_APP_SRC(in.src), b);
        require(error_of([&] { in.reader->read(frame); }).find("unsupported") != std::string::npos, "geometry not negotiated");
    }
    {
        constexpr s7video::PackedLayout yuy2{s7::PackedPixelFormat::Yuy2Limited, 6, 2, 12};
        Input in(gst_caps_from_string("video/x-raw,format=YUY2,width=6,height=2,framerate=25/1,colorimetry=1:4:0:0"), 1, yuy2);
        in.push(gst_buffer_new_allocate(nullptr, 24, nullptr));
        std::vector<std::byte> yuv(yuy2.frame_bytes());
        require(error_of([&] { in.reader->read(yuv); }).find("limited (16-235)") != std::string::npos, "full-range YUY2 refused");
    }
}

void gray_output() {
    GstElement* sink{};
    auto fragment = app_fragment("appsink", "sink", &sink);
    g_object_set(sink, "sync", FALSE, nullptr);
    GstGrayFrameWriter writer(std::move(fragment), 3, 2, {25, 1}, 2);
    require(writer.row_stride() == 4, "GRAY8 rows padded to four bytes");
    writer.start(Clock::now() + 1s);
    const std::array<std::uint8_t, 6> pixels{1, 2, 3, 4, 5, 6};
    writer.write(pixels, s7::ArraySourceOccurrence{7, 1, 42},
                 s7::ArrayMediaTiming{s7::MediaPresentationTime{80, {1000, 1}}, true}, Clock::now() + 1s);
    SamplePtr sample(gst_app_sink_try_pull_sample(GST_APP_SINK(sink), GST_SECOND));
    require(static_cast<bool>(sample), "output frame delivered");
    auto* buffer = gst_sample_get_buffer(sample.get());
    GstMapInfo map;
    gst_buffer_map(buffer, &map, GST_MAP_READ);
    const std::array<std::uint8_t, 8> expected{1, 2, 3, 0, 4, 5, 6, 0};
    require(map.size == 8 && std::memcmp(map.data, expected.data(), 8) == 0, "compact pixels with zero row padding");
    gst_buffer_unmap(buffer, &map);
    require(GST_BUFFER_PTS(buffer) == 80 * GST_MSECOND && GST_BUFFER_OFFSET(buffer) == 42 &&
            GST_BUFFER_FLAG_IS_SET(buffer, GST_BUFFER_FLAG_DISCONT), "PTS, sequence and discontinuity carried");
    require(caps_string(gst_sample_get_caps(sample.get())).find("GRAY8") != std::string::npos, "GRAY8 caps");
    writer.finish(Clock::now() + 1s);
}
// GS-X: starts and stops are bounded. FIFOs make elements block: filesrc in
// open() without a writer, filesink in open() without a reader, and filesrc in
// read() while a writer stays silent.
namespace fs = std::filesystem;

bool fifo_has_reader(const fs::path& fifo) {
    const int fd = open(fifo.c_str(), O_WRONLY | O_NONBLOCK); // ENXIO without a reader.
    if (fd < 0) return false;
    close(fd);
    return true;
}

std::string raw_source(const fs::path& fifo) {
    return "filesrc location=" + fifo.string() + " ! rawvideoparse format=rgb width=5 height=3 framerate=25/1 "
           "plane-strides=<16>";
}

GstPackedFrameReader file_reader(const fs::path& fifo, const std::atomic<bool>* cancel = nullptr) {
    return GstPackedFrameReader(parse_fragment(raw_source(fifo), Media::Video, Role::Source, false), rgb, s7::Rate{25, 1},
                                GstPackedFrameReader::Options{1, 2, 300ms, cancel});
}

void bounded_lifecycle() {
    const auto work = fs::temp_directory_path() / ("s7gst-video-bridge-" + std::to_string(getpid()));
    fs::create_directories(work);
    const auto fifo = work / "frames.fifo"; // A fresh name: see gs_a1.py stalled().
    require(mkfifo(fifo.c_str(), 0600) == 0, "fifo");

    {   // Input without a writer: the deadline ends the start; the source lets go of the FIFO.
        auto reader = file_reader(fifo);
        const auto begin = Clock::now();
        require(error_of([&] { reader.start(Clock::now() + 300ms); }).find("did not start before the deadline") !=
                std::string::npos, "input start times out");
        require(Clock::now() - begin >= 300ms && Clock::now() - begin < 1500ms, "input start honours the deadline");
        reader.stop();
        require(!fifo_has_reader(fifo), "input released the FIFO");
    }
    {   // The same start, cancelled.
        std::atomic<bool> cancel{};
        auto reader = file_reader(fifo, &cancel);
        std::jthread canceller([&] { std::this_thread::sleep_for(200ms); cancel = true; });
        const auto begin = Clock::now();
        bool cancelled = false;
        try { reader.start(Clock::time_point::max()); } catch (const Cancelled&) { cancelled = true; }
        require(cancelled && Clock::now() - begin < 1500ms, "input start cancelled promptly");
        reader.stop();
        require(!fifo_has_reader(fifo), "cancelled input released the FIFO");
    }
    {   // Output without a reader.
        GstGrayFrameWriter writer(parse_fragment("filesink location=" + fifo.string(), Media::Video, Role::Sink, false),
                                  3, 2, {25, 1}, 2);
        const auto begin = Clock::now();
        require(error_of([&] { writer.start(Clock::now() + 300ms); }).find("did not start before the deadline") !=
                std::string::npos, "output start times out");
        require(Clock::now() - begin < 1500ms, "output start honours the deadline");
        writer.stop();
    }
    {   // A writer that stays silent holds filesrc in read(): the stop is left
        // behind after its grace and finishes once the writer closes.
        const int writer = open(fifo.c_str(), O_RDWR); // Linux: never blocks, keeps a writer.
        require(writer >= 0, "silent writer");
        {
            auto reader = file_reader(fifo);
            reader.start(Clock::now() + 1s);
            std::vector<std::byte> frame(rgb.frame_bytes());
            require(error_of([&] { reader.read(frame); }).find("stalled") != std::string::npos, "silent source stalls");
            const auto begin = Clock::now();
            reader.stop();
            require(Clock::now() - begin < 1500ms, "stop bounded while the source is blocked in read()");
        }
        close(writer);
        const auto give_up = Clock::now() + 5s;
        while (fifo_has_reader(fifo) && Clock::now() < give_up) std::this_thread::sleep_for(10ms);
        require(!fifo_has_reader(fifo), "the abandoned stop finished after the writer closed");
    }
    fs::remove_all(work);
}
} // namespace

int main() try {
    ensure_initialized();
    padded_sequence();
    flagged_discontinuity();
    faults();
    gray_output();
    bounded_lifecycle();
    std::cout << "GStreamer video bridge checks passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
