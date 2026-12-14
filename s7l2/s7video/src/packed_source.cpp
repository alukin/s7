// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "packed_source.hpp"
#include "s7video/packed_frame.hpp"
#include <s7/array_port.hpp>
#include <s7/json_parse.hpp>
#include <filesystem>
#include <fstream>

namespace s7video {
namespace {
using namespace s7;

void validate_successor(const ArraySourceOccurrence& previous, const FramePosition& current) {
    if (current.origin.source_id != previous.source_id || current.origin.epoch != previous.epoch)
        throw std::invalid_argument("Video source or segment changed during the run.");
    const auto next = current.origin.sequence;
    if (next <= previous.sequence || (next-previous.sequence != 1 && !current.timing.discontinuity_before))
        throw std::invalid_argument("Video sequence is repeated, reversed or has an unreported gap.");
}

class RawReplay final : public PackedFrameReader {
public:
    explicit RawReplay(const std::filesystem::path& path) {
        std::ifstream file(path, std::ios::binary);
        if (!file) throw std::runtime_error("Cannot open video capture manifest.");
        constexpr auto limit = packed_capture_manifest_max_bytes;
        std::string text(limit+1, '\0');
        file.read(text.data(), text.size());
        if (file.bad() || file.gcount() > static_cast<std::streamsize>(limit))
            throw std::runtime_error("Unreadable video manifest or exceeds 4 MiB.");
        text.resize(file.gcount());
        const auto json = parse_json(text);
        const auto& root = json.as_object();
        if (root.at("document_kind") != "s7.packed_video_capture" || root.at("format_version") != 1)
            throw std::invalid_argument("Unsupported video capture format.");
        layout_ = {packed_format(root.at("format").as_string()), root.at("width").as_int64(),
                   root.at("height").as_int64(), root.at("stride").as_int64()};
        const auto bytes = layout_.frame_bytes();
        rate_ = rational(root.at("frame_rate"));
        auto timebase = rational(root.at("pts_ticks_per_second"));
        const auto source = root.at("stream_id").to_number<std::uint64_t>();
        const auto segment = root.at("segment").to_number<std::uint64_t>();
        const auto& frames = root.at("frames").as_array();
        if (frames.empty()) throw std::invalid_argument("Empty video capture.");
        for (const auto& value : frames) {
            const auto& f = value.as_object();
            FramePosition pos{{source, segment, f.at("sequence").to_number<std::uint64_t>()},
                              {{}, f.at("discontinuity_before").as_bool()}, false};
            if (!positions_.empty()) validate_successor(positions_.back().origin, pos);
            const auto& pts = f.at("pts");
            if (!pts.is_null()) pos.timing.presentation_time = MediaPresentationTime{pts.to_number<std::int64_t>(), timebase};
            positions_.push_back(pos);
        }
        positions_.back().last = true;
        auto raw = path.parent_path()/std::string(root.at("payload").as_string());
        input_.open(raw, std::ios::binary | std::ios::ate);
        if (!input_ || input_.tellg() != static_cast<std::streamoff>(frames.size()*std::uint64_t(bytes)))
            throw std::runtime_error("Raw video payload length differs from frame manifest.");
        input_.seekg(0);
    }

    const PackedLayout& layout() const override { return layout_; }
    Rate rate() const override { return rate_; }
    FramePosition read(std::span<std::byte> destination) override {
        if (next_ == positions_.size()) throw std::runtime_error("End of packed video capture.");
        if (destination.size() != layout_.frame_bytes()) throw std::logic_error("Packed video buffer size mismatch.");
        if (!input_.read(reinterpret_cast<char*>(destination.data()), destination.size()))
            throw std::runtime_error("Truncated packed video frame.");
        return positions_[next_++];
    }

private:
    static Rate rational(const boost::json::value& v) {
        const auto& a = v.as_array();
        if (a.size() != 2) throw std::invalid_argument("Expected rational video rate.");
        return Rate::reduced(a[0].to_number<std::uint64_t>(), a[1].to_number<std::uint64_t>());
    }
    PackedLayout layout_{};
    Rate rate_{};
    std::ifstream input_;
    std::vector<FramePosition> positions_;
    std::size_t next_{};
};

class PackedFrameSource final : public ArrayElement, public PackedFrameBinding {
public:
    explicit PackedFrameSource(const ElementCreationContext& c)
        : ArrayElement("PackedFrameSource", true), layout_{packed_format(c.get_string("format")), c.get_int("width"),
              c.get_int("height"), c.get_int("stride")}, rate_(Rate::from_hz(c.get_real("frame_rate"))),
          manifest_(c.get_string("manifest")), shape_(SignalType::U8, std::array{static_cast<std::int64_t>(layout_.frame_bytes())}),
          pool_(shape_, 2, 1, std::make_shared<ArrayMemoryBudget>(3*shape_.byte_size())),
          output_(register_array_output("out", shape_)) {
        register_output(1, "eof", SignalType::U8, &eof_);
    }
    void bind(std::unique_ptr<PackedFrameReader> reader) override {
        if (reader_ || faulted_) throw std::logic_error("Packed frame source already bound or faulted.");
        if (!reader || reader->layout() != layout_ || reader->rate() != rate_)
            throw std::invalid_argument("Video source layout or rate differs from the model.");
        reader_ = std::move(reader);
    }
    std::optional<Rate> declared_rate() const override { return rate_; }
    void on_step_failure() noexcept override { faulted_ = true; }
    void step() override {
        if (faulted_) throw std::runtime_error("Reopen the packed frame source after a failed step.");
        if (eof_) throw std::runtime_error("End of packed video capture.");
        if (!reader_) bind(std::make_unique<RawReplay>(manifest_));
        auto writer = pool_.try_acquire();
        if (!writer) throw std::runtime_error("Packed frame source pool exhausted.");
        const auto position = reader_->read(writer->bytes());
        if (previous_) validate_successor(*previous_, position);
        static_cast<void>(output_.exchange({std::move(*writer).seal(), position.origin, {}, {}, {}, {}, position.timing, layout_}));
        previous_ = position.origin;
        eof_ = position.last;
    }
private:
    PackedLayout layout_;
    Rate rate_;
    std::filesystem::path manifest_;
    ArrayDescriptor shape_;
    ArrayPool pool_;
    ArrayOutputSlot& output_;
    std::unique_ptr<PackedFrameReader> reader_;
    std::optional<ArraySourceOccurrence> previous_;
    std::uint8_t eof_{};
    bool faulted_{};
};
}

std::unique_ptr<s7::Element> make_packed_source(const s7::ElementCreationContext& context) {
    return std::make_unique<PackedFrameSource>(context);
}
}
