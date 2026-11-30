// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/net_arrays.hpp"
#include "s7/net.hpp"
#include "s7/wire_format.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace s7 {

NetArrayElement::NetArrayElement(const std::string_view type_name, stream::StreamConfig config, ArrayDescriptor descriptor,
                                 const transport::StreamRole role)
    : ArrayElement(type_name, true), config_(std::move(config)), descriptor_(std::move(descriptor)), role_(role)
{
}

NetArrayElement::~NetArrayElement()
{
    if (endpoint_ && handle_.valid()) endpoint_->close_stream(handle_);
}

std::optional<Rate> NetArrayElement::declared_rate() const
{
    if (!config_.sample_rate) return std::nullopt;
    return Rate::reduced(config_.sample_rate->numerator, config_.sample_rate->denominator);
}

bool NetArrayElement::ensure_stream()
{
    if (handle_.valid()) return true;
    if (!endpoint_) endpoint_ = RuntimeNetContext::endpoint();
    if (!endpoint_) return false;
    handle_ = role_ == transport::StreamRole::Producer ? endpoint_->open_producer(config_) : endpoint_->open_consumer(config_);
    return true;
}

void NetArrayElement::raise_fault(const stream::FaultCode code) const
{
    throw std::runtime_error(std::string(type_name()) + " stream " + wire::to_string(config_.stream_id) + " faulted: " +
                             stream::to_string(code) + ".");
}

NetArraySink::NetArraySink(stream::StreamConfig config, ArrayDescriptor descriptor)
    : NetArrayElement("NetArraySink", std::move(config), descriptor, transport::StreamRole::Producer)
{
    register_array_input(port_names::in, std::move(descriptor));
}

void NetArraySink::step()
{
    const auto view = array_input(0).view();
    if (repeat_) {
        repeat_ = false; // this sample is already on the stream; it is not sent twice
        return;
    }
    acted_ = false;
    if (!ensure_stream()) return; // no network endpoint: a local run without peers
    const auto result = endpoint_->publish(handle_, view.bytes().data(), descriptor_.element_count());
    if (result.fault != stream::FaultCode::None) raise_fault(result.fault);
    acted_ = true;
}

NetArraySource::NetArraySource(stream::StreamConfig config, ArrayDescriptor descriptor, const std::size_t execution_slots)
    : NetArrayElement("NetArraySource", std::move(config), descriptor, transport::StreamRole::Consumer),
      pool_(descriptor, execution_slots, 0, std::make_shared<ArrayMemoryBudget>(descriptor.byte_size() * execution_slots)),
      output_(register_array_output(port_names::out, descriptor))
{
}

void NetArraySource::step()
{
    if (repeat_) {
        repeat_ = false; // the array received for this sample, not the stream's next one
        static_cast<void>(output_.exchange({received_}));
        return;
    }
    acted_ = false;
    received_ = {}; // its slot returns to the pool
    const bool network = ensure_stream();
    if (!network && published_) return; // a local run without peers keeps its zeros
    auto writer = pool_.try_acquire();
    if (!writer) throw std::runtime_error("NetArraySource execution pool cannot supply an output.");
    auto bytes = writer->bytes();
    if (!network) {
        std::ranges::fill(bytes, std::byte{0});
    } else {
        const auto result = endpoint_->receive(handle_, bytes.data(), descriptor_.element_count());
        if (result.fault != stream::FaultCode::None) raise_fault(result.fault);
    }
    received_ = std::move(*writer).seal();
    static_cast<void>(output_.exchange({received_}));
    published_ = true;
    acted_ = network;
}

void register_net_array_elements(ElementRegistry& registry, const ElementMetadataLibrary& metadata,
                                 const std::function<stream::StreamConfig(const ElementCreationContext&, SignalType)>& base_config)
{
    // The array's type and shape, and its stream: whole arrays per packet.
    const auto parse = [base_config](const ElementCreationContext& ctx) {
        const auto& name = ctx.metadata.type_name;
        const auto type = parse_signal_type(ctx.has_param("type") ? ctx.get_string("type") : std::string("F32"));
        std::vector<std::int64_t> extents;
        if (const auto* shape = ctx.params.if_contains("shape"); shape && shape->is_array()) {
            for (const auto& extent : shape->as_array()) {
                if (!(extent.is_int64() || extent.is_uint64()) || extent.to_number<std::int64_t>() < 1)
                    throw std::invalid_argument(name + " parameter 'shape' must list positive extents.");
                extents.push_back(extent.to_number<std::int64_t>());
            }
        }
        if (extents.empty()) throw std::invalid_argument(name + " needs a 'shape' with at least one extent.");
        ArrayDescriptor descriptor(type, extents);
        auto config = base_config(ctx, type);
        const auto per_packet = ctx.has_param("max_arrays_per_packet") ? ctx.get_int("max_arrays_per_packet") : 1;
        if (per_packet < 1) throw std::invalid_argument(name + " parameter 'max_arrays_per_packet' must be at least 1.");
        if (descriptor.byte_size() > wire::kMaxPayloadBytes / static_cast<std::size_t>(per_packet))
            throw std::invalid_argument(name + ": " + std::to_string(per_packet) + " array(s) of " + std::to_string(descriptor.byte_size()) +
                                        " bytes exceed one packet's payload (" + std::to_string(wire::kMaxPayloadBytes) +
                                        " bytes); arrays are not split across packets.");
        if (descriptor.element_count() * static_cast<std::size_t>(per_packet) > std::numeric_limits<std::uint32_t>::max())
            throw std::invalid_argument(name + ": too many elements per packet.");
        config.array_elements = static_cast<std::uint32_t>(descriptor.element_count());
        config.max_elements_per_packet = config.array_elements * static_cast<std::uint32_t>(per_packet);
        return std::pair{std::move(config), std::move(descriptor)};
    };
    if (!registry.find("NetArraySink")) {
        registry.register_element(ElementDescriptor("NetArraySink", [parse](const ElementCreationContext& ctx) -> std::unique_ptr<Element> {
            auto [config, descriptor] = parse(ctx);
            return std::make_unique<NetArraySink>(std::move(config), std::move(descriptor));
        }, metadata.at("NetArraySink"), true));
    }
    if (!registry.find("NetArraySource")) {
        registry.register_element(ElementDescriptor("NetArraySource", [parse](const ElementCreationContext& ctx) -> std::unique_ptr<Element> {
            auto [config, descriptor] = parse(ctx);
            const auto slots = ctx.has_param("execution_slots") ? ctx.get_int("execution_slots") : 3;
            if (slots < 2 || slots > 64) throw std::invalid_argument("NetArraySource 'execution_slots' must be 2 to 64.");
            return std::make_unique<NetArraySource>(std::move(config), std::move(descriptor), static_cast<std::size_t>(slots));
        }, metadata.at("NetArraySource"), true));
    }
}

} // namespace s7
