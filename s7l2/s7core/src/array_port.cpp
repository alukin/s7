// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/array_port.hpp"

#include <utility>

namespace s7 {

std::size_t PackedImageLayout::frame_bytes() const {
    if (width < 1 || height < 1 || width > 4096 || height > 4096)
        throw std::invalid_argument("Packed frame width and height must be between 1 and 4096 pixels.");
    if (format != PackedPixelFormat::RGB24 && format != PackedPixelFormat::Yuy2Limited)
        throw std::invalid_argument("Unsupported packed pixel format.");
    const auto row = format == PackedPixelFormat::RGB24 ? 3*width : 4*((width+1)/2);
    if (stride < row || stride > (32*1024*1024)/height)
        throw std::invalid_argument("Invalid packed frame stride or frame exceeds 32 MiB.");
    return static_cast<std::size_t>(height*stride);
}

std::span<const std::byte> ArrayValue::encoded_bytes() const &
{
    const auto view = lease.view();
    if (!view.descriptor().mjpeg() || !packet_bytes || *packet_bytes < 4 || *packet_bytes > view.bytes().size())
        throw std::invalid_argument("Invalid MJPEG packet lease or payload length.");
    return view.bytes().first(*packet_bytes);
}

ArrayOutputSlot::ArrayOutputSlot(ArrayDescriptor descriptor) : descriptor_(std::move(descriptor))
{
    if (descriptor_.rank() == 0) throw std::invalid_argument("An array output requires a positive rank.");
}

const ArrayValue& ArrayOutputSlot::graph_value() const noexcept
{
    if (mode_ == Mode::MemoryEvaluating && staged_) return *staged_;
    if (mode_ == Mode::Direct && candidate_) return *candidate_;
    return published_;
}

DenseCpuArrayView ArrayOutputSlot::view() const & { return graph_value().lease.view(); }

ArrayValue ArrayOutputSlot::exchange(ArrayValue&& next)
{
    if (!next && (next.origin || next.sample_window || next.spectrum || next.image || next.packet_bytes || next.media_timing || next.packed_image)) {
        throw std::invalid_argument("An empty array value cannot carry metadata.");
    }
    if (next.lease.retention_) {
        throw std::invalid_argument("An array output requires an execution lease.");
    }
    if (next && next.lease.view().descriptor() != descriptor_) {
        throw std::invalid_argument("Array lease does not match the output descriptor.");
    }
    if (next && descriptor_.mjpeg()) {
        if (next.image || next.sample_window || next.spectrum)
            throw std::invalid_argument("MJPEG packets can carry source identity and media timing.");
        static_cast<void>(next.encoded_bytes());
    } else if (next.packet_bytes) {
        throw std::invalid_argument("Packet payload length requires an encoded port.");
    }
    if (next.packed_image && (next.image || next.spectrum || next.sample_window || descriptor_.mjpeg() ||
        descriptor_.rank() != 1 || descriptor_.type() != SignalType::U8 ||
        descriptor_.byte_size() != next.packed_image->frame_bytes()))
        throw std::invalid_argument("Packed image layout does not match the U8 frame plane.");
    if (next.media_timing) {
        if (!next.image && !next.packed_image && !descriptor_.mjpeg())
            throw std::invalid_argument("Media timing requires an image or encoded packet.");
        if (const auto& time = next.media_timing->presentation_time;
            time && (!time->ticks_per_second.numerator || !time->ticks_per_second.denominator))
            throw std::invalid_argument("Media presentation time requires a positive time base.");
    }
    if (next.image) {
        const auto extents = descriptor_.extents();
        const auto format = next.image->pixel_format;
        const bool gray = format == ImagePixelFormat::Gray8 && extents.size() == 2;
        const bool rgb = format == ImagePixelFormat::RGB8 && extents.size() == 3 && extents[2] == 3;
        if (descriptor_.type() != SignalType::U8 || (!gray && !rgb)) {
            throw std::invalid_argument("Image pixel format does not match the array descriptor.");
        }
    }
    if (mode_ == Mode::Standalone) return std::exchange(published_, std::move(next));
    if (mode_ == Mode::MemoryIdle || (mode_ == Mode::MemoryEvaluating && !next)) {
        throw std::invalid_argument("Causal array memory requires a value written during evaluation.");
    }

    // Preserve the committed lease for both observation and rollback.
    auto previous = candidate_ ? std::move(*candidate_) : graph_value();
    candidate_.emplace(std::move(next));
    return previous;
}

void ArrayOutputSlot::commit(const std::uint64_t domain_step) noexcept
{
    if (mode_ == Mode::MemoryEvaluating) {
        if (staged_) published_ = std::move(*staged_);
        staged_ = std::move(candidate_);
        mode_ = Mode::MemoryIdle;
    } else if (candidate_) {
        published_ = std::move(*candidate_);
    }
    candidate_.reset();
    committed_step_ = domain_step;
}

void ArrayOutputSlot::abort_evaluation() noexcept
{
    candidate_.reset();
    if (mode_ == Mode::MemoryEvaluating) mode_ = Mode::MemoryIdle;
}

std::expected<ArrayValue, ArrayPoolError> ArrayOutputSlot::try_retain(
    const ArrayPool::Retention& retention) const
{
    if (mode_ != Mode::Standalone && committed_step_ == 0) return std::unexpected(ArrayPoolError::InvalidLease);
    auto lease = retention.try_retain(published_.lease);
    if (!lease) return std::unexpected(lease.error());
    return ArrayValue{std::move(*lease), published_.origin, published_.sample_window, published_.spectrum,
                      published_.image, published_.packet_bytes, published_.media_timing, published_.packed_image};
}

ArrayInputBinding::ArrayInputBinding(ArrayDescriptor descriptor) : descriptor_(std::move(descriptor))
{
    if (descriptor_.rank() == 0) throw std::invalid_argument("An array input requires a positive rank.");
}

void ArrayInputBinding::bind(const ArrayOutputSlot& producer)
{
    if (producer.descriptor() != descriptor_) {
        throw std::invalid_argument("Array output descriptor does not match the input descriptor.");
    }
    source_ = &producer;
}

const ArrayOutputSlot& ArrayInputBinding::source() const
{
    if (!source_) throw std::logic_error("Array input is unbound.");
    return *source_;
}

DenseCpuArrayView ArrayInputBinding::view() const & { return source().view(); }

ArrayValue ArrayInputBinding::share() const
{
    const auto& current = source().graph_value();
    if (!current) throw std::logic_error("Array input has no value.");
    return current;
}

void ArrayElement::register_array_input(const std::string_view name, ArrayDescriptor descriptor)
{
    const auto index = input_count();
    auto binding = std::make_unique<ArrayInputBinding>(std::move(descriptor));
    array_inputs_.resize(index + 1);
    register_input(index, name, binding->descriptor().type(), nullptr, &binding->descriptor());
    array_inputs_[index] = std::move(binding);
}

ArrayOutputSlot& ArrayElement::register_array_output(const std::string_view name, ArrayDescriptor descriptor)
{
    const auto index = output_count();
    auto slot = std::make_unique<ArrayOutputSlot>(std::move(descriptor));
    array_outputs_.resize(index + 1);
    register_output(index, name, slot->descriptor().type(), nullptr, &slot->descriptor());
    array_outputs_[index] = std::move(slot);
    return *array_outputs_[index];
}

void ArrayElement::bind_array_input(const std::size_t index, const ArrayOutputSlot& source)
{
    if (index >= array_inputs_.size() || !array_inputs_[index]) {
        throw std::invalid_argument("Port is not an array input.");
    }
    array_inputs_[index]->bind(source);
}

const ArrayInputBinding& ArrayElement::array_input(const std::size_t index) const &
{
    if (index >= array_inputs_.size() || !array_inputs_[index]) {
        throw std::invalid_argument("Port is not an array input.");
    }
    return *array_inputs_[index];
}

const ArrayOutputSlot& ArrayElement::array_output(const std::size_t index) const &
{
    if (index >= array_outputs_.size() || !array_outputs_[index]) {
        throw std::invalid_argument("Port is not an array output.");
    }
    return *array_outputs_[index];
}

} // namespace s7
