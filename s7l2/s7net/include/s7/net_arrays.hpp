// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#ifndef S7NET_INCLUDE_S7_NET_ARRAYS_HPP
#define S7NET_INCLUDE_S7_NET_ARRAYS_HPP

#include <functional>

#include "s7/array_pool.hpp"
#include "s7/array_port.hpp"
#include "s7/element_registry.hpp"
#include "s7/metadata_json.hpp"
#include "s7/transport.hpp"

namespace s7 {

/// Explicit network boundary for array-valued wires (S7_Architecture_Overview.md,
/// "Explicit Network Boundaries"). One array value per graph step travels as
/// element_count consecutive elements of a lossless packet stream (wire protocol
/// v1); every packet holds whole arrays (StreamConfig::array_elements). The
/// stream's delivery, faults and recovery are those of NetSink / NetSource.
class NetArrayElement : public ArrayElement {
public:
    ~NetArrayElement() override;
    [[nodiscard]] const stream::StreamConfig& stream_config() const { return config_; }
    [[nodiscard]] const ArrayDescriptor& descriptor() const { return descriptor_; }
    // A retried sample reuses what this element sent or received in the failed
    // attempt: the stream keeps one array per committed step (ADR-029).
    void on_step_repeats() noexcept override { repeat_ = acted_; }
    // The node's endpoint, bound before the first step (bind_network_endpoint);
    // an unbound element uses RuntimeNetContext's at its first step.
    void bind_endpoint(transport::RuntimeNetEndpointPtr endpoint) { if (!handle_.valid()) endpoint_ = std::move(endpoint); }
    [[nodiscard]] std::optional<Rate> declared_rate() const override;

protected:
    NetArrayElement(std::string_view type_name, stream::StreamConfig config, ArrayDescriptor descriptor,
                    transport::StreamRole role);
    bool ensure_stream();
    [[noreturn]] void raise_fault(stream::FaultCode code) const;

    stream::StreamConfig config_;
    ArrayDescriptor descriptor_;
    transport::StreamRole role_;
    transport::RuntimeNetEndpointPtr endpoint_;
    transport::StreamHandle handle_{};
    bool acted_{};  // sent or received in the current attempt of this sample
    bool repeat_{}; // the next step() repeats a sample this element already acted in
};

/// Publishes its input array each step.
class NetArraySink final : public NetArrayElement {
public:
    NetArraySink(stream::StreamConfig config, ArrayDescriptor descriptor);
    void step() override;
};

/// Outputs the next received array each step, waiting up to max_wait_ms
/// (then UNDERRUN, as NetSource). Values are never repeated or invented; a
/// local run without a network endpoint outputs zeros.
class NetArraySource final : public NetArrayElement {
public:
    NetArraySource(stream::StreamConfig config, ArrayDescriptor descriptor, std::size_t execution_slots);
    void step() override;

private:
    ArrayPool pool_;
    ArrayOutputSlot& output_;
    ArrayPool::ReadLease received_; // the array received for the current sample, for its retry
    bool published_{};
};

void register_net_array_elements(ElementRegistry& registry, const ElementMetadataLibrary& metadata,
                                 const std::function<stream::StreamConfig(const ElementCreationContext&, SignalType)>& base_config);

} // namespace s7

#endif // S7NET_INCLUDE_S7_NET_ARRAYS_HPP
