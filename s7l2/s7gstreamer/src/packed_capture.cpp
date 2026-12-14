// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "packed_capture.hpp"
#include "video_bridge.hpp"

#include <boost/json/object.hpp>
#include <boost/json/serialize.hpp>
#include <algorithm>

namespace s7gst {
namespace fs = std::filesystem;
namespace {
constexpr auto private_file = fs::perms::owner_read | fs::perms::owner_write;
constexpr s7::Rate nanoseconds{1'000'000'000, 1};
constexpr std::string_view smallest_frame_entry = R"({"sequence":0,"pts":0,"discontinuity_before":true})";

boost::json::array rational(s7::Rate rate) { return {rate.numerator, rate.denominator}; }
}

PackedCaptureReader::PackedCaptureReader(std::unique_ptr<s7video::PackedFrameReader> reader, fs::path manifest,
                                         std::uint64_t frames)
    : reader_(std::move(reader)), manifest_(std::move(manifest)), payload_(manifest_), staging_(manifest_), frames_(frames) {
    if (frames_ > s7video::packed_capture_manifest_max_bytes / smallest_frame_entry.size())
        throw std::invalid_argument("Requested frames cannot fit in a packed capture manifest");
    if (manifest_.filename().empty()) throw std::invalid_argument("--record-input requires a manifest file path");
    payload_ += ".raw";
    staging_ += ".s7-recording";
    positions_.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(frames_, 1024)));
    if (fs::exists(fs::symlink_status(manifest_)) || fs::exists(fs::symlink_status(payload_)) ||
        !fs::create_directory(staging_))
        throw std::runtime_error("Packed capture destination, payload or staging directory already exists");
    try {
        fs::permissions(staging_, fs::perms::owner_all);
        raw_.exceptions(std::ios::badbit | std::ios::failbit);
        raw_.open(staging_ / "frames.raw", std::ios::binary);
    } catch (...) {
        cleanup();
        throw;
    }
}

PackedCaptureReader::~PackedCaptureReader() { cleanup(); }

void PackedCaptureReader::cleanup() noexcept {
    raw_.exceptions(std::ios::goodbit);
    if (raw_.is_open()) raw_.close();
    std::error_code ignored;
    fs::remove(staging_ / "frames.raw", ignored);
    fs::remove(staging_ / "manifest.json", ignored);
    fs::remove(staging_, ignored);
}

s7video::FramePosition PackedCaptureReader::read(std::span<std::byte> destination) {
    const auto position = reader_->read(destination);
    if (positions_.empty()) {
        stream_ = position.origin.source_id;
        segment_ = position.origin.epoch;
    }
    boost::json::value pts;
    if (const auto& time = position.timing.presentation_time) {
        if (time->ticks_per_second != nanoseconds) throw std::logic_error("Unexpected GStreamer capture timebase");
        pts = time->ticks;
    }
    boost::json::object entry{{"sequence", position.origin.sequence}, {"pts", pts},
                              {"discontinuity_before", position.timing.discontinuity_before}};
    index_bytes_ += boost::json::serialize(entry).size() + !positions_.empty();
    if (index_bytes_ > s7video::packed_capture_manifest_max_bytes)
        throw std::runtime_error("Packed capture frame index exceeds the replay manifest limit");
    raw_.write(reinterpret_cast<const char*>(destination.data()), static_cast<std::streamsize>(destination.size()));
    positions_.emplace_back(std::move(entry));
    return position;
}

void PackedCaptureReader::finish(const VideoReaderStats& stats) {
    if (positions_.size() != frames_) throw std::logic_error("Cannot publish an incomplete packed capture");
    raw_.close();
    const auto& geometry = layout();
    const boost::json::object manifest{
        {"document_kind", "s7.packed_video_capture"}, {"format_version", 1},
        {"width", geometry.width}, {"height", geometry.height}, {"stride", geometry.stride},
        {"format", geometry.format == s7::PackedPixelFormat::RGB24 ? "rgb24" : "yuy2_limited"},
        {"stream_id", stream_}, {"segment", segment_}, {"frame_rate", rational(rate())},
        {"pts_ticks_per_second", rational(nanoseconds)}, {"pts_domain", "gstreamer-buffer-pts"},
        {"source_sequence_frames", stats.source_sequence_frames}, {"input_caps", stats.caps},
        {"payload", payload_.filename().string()}, {"frames", std::move(positions_)}};
    const auto data = boost::json::serialize(manifest);
    if (data.size() >= s7video::packed_capture_manifest_max_bytes)
        throw std::runtime_error("Packed capture manifest exceeds the replay manifest limit");
    const auto draft = staging_ / "manifest.json";
    std::ofstream output;
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.open(draft, std::ios::binary);
    output << data << '\n';
    output.close();
    const auto raw = staging_ / "frames.raw";
    fs::permissions(raw, private_file);
    fs::permissions(draft, private_file);
    fs::create_hard_link(raw, payload_);
    try {
        fs::create_hard_link(draft, manifest_); // Publish the index only when the payload is readable.
    } catch (...) {
        std::error_code ignored;
        fs::remove(payload_, ignored);
        throw;
    }
}

} // namespace s7gst
