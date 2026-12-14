// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include <s7video/packed_frame.hpp>

#include <boost/json/array.hpp>
#include <filesystem>
#include <fstream>

namespace s7gst {

struct VideoReaderStats;

// Records the owned input plane and metadata that the model receives.
class PackedCaptureReader final : public s7video::PackedFrameReader {
public:
    PackedCaptureReader(std::unique_ptr<s7video::PackedFrameReader> reader, std::filesystem::path manifest,
                        std::uint64_t frames);
    ~PackedCaptureReader() override;

    const s7video::PackedLayout& layout() const override { return reader_->layout(); }
    s7::Rate rate() const override { return reader_->rate(); }
    s7video::FramePosition read(std::span<std::byte> destination) override;
    void finish(const VideoReaderStats& stats);

private:
    void cleanup() noexcept;

    std::unique_ptr<s7video::PackedFrameReader> reader_;
    std::filesystem::path manifest_, payload_, staging_;
    const std::uint64_t frames_;
    std::ofstream raw_;
    boost::json::array positions_;
    std::size_t index_bytes_{};
    std::uint64_t stream_{}, segment_{};
};

} // namespace s7gst
