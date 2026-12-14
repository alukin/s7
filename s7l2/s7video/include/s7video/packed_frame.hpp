// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include <s7/array_value.hpp>
#include <cstddef>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>

namespace s7video {

inline constexpr std::size_t packed_capture_manifest_max_bytes = 4 * 1024 * 1024;

using PackedLayout = s7::PackedImageLayout;
inline s7::PackedPixelFormat packed_format(std::string_view format) {
    if (format == "rgb24") return s7::PackedPixelFormat::RGB24;
    if (format == "yuy2_limited") return s7::PackedPixelFormat::Yuy2Limited;
    throw std::invalid_argument("Packed frame format must be rgb24 or yuy2_limited.");
}

struct FramePosition {
    s7::ArraySourceOccurrence origin;
    s7::ArrayMediaTiming timing;
    bool last;
};

// The host owns source selection. One read fills exactly one owned packed plane.
// A failed read faults this run. No asynchronous producer borrows the destination.
class PackedFrameReader {
public:
    virtual ~PackedFrameReader() = default;
    virtual const PackedLayout& layout() const = 0;
    virtual s7::Rate rate() const = 0;
    virtual FramePosition read(std::span<std::byte> destination) = 0;
};

class PackedFrameBinding {
public:
    virtual ~PackedFrameBinding() = default;
    virtual void bind(std::unique_ptr<PackedFrameReader>) = 0;
};

} // namespace s7video
