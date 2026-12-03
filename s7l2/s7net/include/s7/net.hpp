// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7NET_INCLUDE_S7_NET_HPP
#define S7NET_INCLUDE_S7_NET_HPP

#include <string>
#include <string_view>
#include <cstdint>
#include <memory>
#include <vector>

#include "s7/core.hpp"
#include "s7/packet_boundary.hpp"
#include "s7/transport.hpp"

namespace s7 {

struct NodeEndpoint {
    std::string node_id;
    std::string address;
};

struct NetworkBoundary {
    std::string schema_name;
    std::string element_id;
    std::string direction;
};

class NetTopology {
public:
    void add_node(NodeEndpoint endpoint);
    void add_boundary(NetworkBoundary boundary);

    [[nodiscard]] const std::vector<NodeEndpoint>& nodes() const;
    [[nodiscard]] const std::vector<NetworkBoundary>& boundaries() const;

private:
    std::vector<NodeEndpoint> nodes_;
    std::vector<NetworkBoundary> boundaries_;
};

// Network boundary elements: one end of a lossless typed stream
// (S7_Network_Wire_Protocol_v1.md). The stream is opened on the runtime's
// endpoint (RuntimeNetContext) at the first step. A stream fault (send log
// overflow, underrun, gap, ...) makes step() throw: the node stops stepping
// rather than run on missing or invented values.
class NetStreamElement : public Element, public PacketBoundary {
public:
    ~NetStreamElement() override;
    bool sends_frames() const noexcept override { return role_ == transport::StreamRole::Producer; }
    std::size_t max_packet_frames() const noexcept override { return config_.max_elements_per_packet; }

    [[nodiscard]] const stream::StreamConfig& stream_config() const { return config_; }
    // The node's endpoint, bound before the first step (bind_network_endpoint);
    // an unbound element uses RuntimeNetContext's at its first step.
    void bind_endpoint(transport::RuntimeNetEndpointPtr endpoint) { if (!handle_.valid()) endpoint_ = std::move(endpoint); }
    // A retried sample reuses what this element sent or received in the failed
    // attempt: the stream keeps one value per committed step (ADR-029).
    void on_step_repeats() noexcept override { repeat_ = acted_; }
    // A stream with a sample rate runs at it: its node's elements and model
    // time must agree, and a different rate needs an explicit Resampler.
    [[nodiscard]] std::optional<Rate> declared_rate() const override
    {
        if (!config_.sample_rate) return std::nullopt;
        return Rate::reduced(config_.sample_rate->numerator, config_.sample_rate->denominator);
    }

protected:
    NetStreamElement(std::string_view type_name, stream::StreamConfig config, transport::StreamRole role);

    // Opens the stream if needed; false when no endpoint is configured.
    bool ensure_stream();
    [[noreturn]] void raise_fault(stream::FaultCode code) const;
    // A NetSink stamps explicit timestamps itself: PROCESSING_TIME from the
    // system clock (UTC, ns since the Unix epoch). MODEL_TIME needs a sample
    // rate and SOURCE_TIME a source that knows it; both throw here.
    static void check_stampable(const stream::StreamConfig& config);
    [[nodiscard]] static std::vector<wire::TimestampRecord> stamp(const stream::StreamConfig& config);

    stream::StreamConfig config_;
    transport::StreamRole role_;
    transport::RuntimeNetEndpointPtr endpoint_;
    transport::StreamHandle handle_{};
    bool acted_{};  // sent or received in the current attempt of this sample
    bool repeat_{}; // the next step() repeats a sample this element already acted in
};

/// NetSink: publishes its input to the stream. Any type.
template <SignalType Type>
class NetSinkT final : public NetStreamElement {
public:
    using value_type = signal_storage_t<Type>;

    explicit NetSinkT(stream::StreamConfig config)
        : NetStreamElement("NetSink", with_type(std::move(config)), transport::StreamRole::Producer)
    {
        register_input(0, port_names::in, Type, nullptr);
        check_stampable(config_);
    }

    void step() override
    {
        const auto value = read_input<value_type>(0);
        if (repeat_) {
            repeat_ = false; // this sample is already on the stream; it is not sent twice
            return;
        }
        acted_ = false;
        if (!ensure_stream()) {
            return; // no network endpoint: a local run without peers
        }
        const auto result = config_.explicit_timestamps() ? endpoint_->publish(handle_, &value, 1, stamp(config_), block_deadline())
                                                          : endpoint_->publish(handle_, &value, 1, {}, block_deadline());
        if (result.fault != stream::FaultCode::None) {
            raise_fault(result.fault);
        }
        acted_ = true;
    }

private:
    static stream::StreamConfig with_type(stream::StreamConfig config)
    {
        config.type = Type;
        return config;
    }
};

/// NetSource: outputs the next value of the stream, waiting for it (up to
/// max_wait). Any type.
template <SignalType Type>
class NetSourceT final : public NetStreamElement {
public:
    using value_type = signal_storage_t<Type>;

    explicit NetSourceT(stream::StreamConfig config)
        : NetStreamElement("NetSource", with_type(std::move(config)), transport::StreamRole::Consumer)
    {
        register_output(0, port_names::out, Type, &output_value_);
    }

    void step() override
    {
        if (repeat_) {
            repeat_ = false; // the value received for this sample, not the stream's next one
            output_value_ = received_;
            return;
        }
        acted_ = false;
        if (!ensure_stream()) {
            return;
        }
        auto result = endpoint_->receive(handle_, &output_value_, 1, block_deadline());
        if (result.fault != stream::FaultCode::None) {
            raise_fault(result.fault);
        }
        last_timestamps_ = std::move(result.timestamps);
        received_ = output_value_;
        acted_ = true;
    }

    // The times of the value output by the last step (empty: unknown).
    [[nodiscard]] const std::vector<wire::TimestampRecord>& last_timestamps() const { return last_timestamps_; }

private:
    static stream::StreamConfig with_type(stream::StreamConfig config)
    {
        config.type = Type;
        return config;
    }

    value_type output_value_{};
    value_type received_{}; // kept apart: a failed step restores output_value_
    std::vector<wire::TimestampRecord> last_timestamps_;
};

using NetSink = NetSinkT<SignalType::F64>;
using NetSource = NetSourceT<SignalType::F64>;

// A stream configuration for a stream id (UUID text) with default limits.
[[nodiscard]] stream::StreamConfig net_stream_config(const std::string& stream_id);

// The RFC 9562 Nil UUID: a network boundary's producer_node / consumer_nodes
// before deployment sets them (the diagram's placement and pairing decide the
// nodes). It never names a node.
inline constexpr std::string_view kUndeployedNode = "00000000-0000-0000-0000-000000000000";
[[nodiscard]] inline bool undeployed_node(const std::string_view uuid) { return uuid.empty() || uuid == kUndeployedNode; }

// The process-wide fallback endpoint, for tools and tests that build graphs
// themselves. A node binds its own endpoint (bind_network_endpoint), so
// several nodes in one process (Studio's documents) never share streams.
class RuntimeNetContext {
public:
    static void set_endpoint(transport::RuntimeNetEndpointPtr endpoint);
    [[nodiscard]] static auto endpoint() -> transport::RuntimeNetEndpointPtr;
};

// Binds every network boundary element of the graph (NetSink / NetSource,
// frame and array boundaries) to the node's endpoint. Returns how many.
std::size_t bind_network_endpoint(const ExecutableGraph& graph, const transport::RuntimeNetEndpointPtr& endpoint);

void register_net_elements(ElementRegistry& registry);

} // namespace s7

#endif // S7NET_INCLUDE_S7_NET_HPP
