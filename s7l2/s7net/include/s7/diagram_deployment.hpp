// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7NET_INCLUDE_S7_DIAGRAM_DEPLOYMENT_HPP
#define S7NET_INCLUDE_S7_DIAGRAM_DEPLOYMENT_HPP

// Deploying one diagram across nodes (S7_Network_Wire_Protocol_v1.md,
// section 12.1, items 1 and 6; S7_Architecture_Overview.md, "Explicit
// Network Boundaries").
//
// Every element of the diagram's schema carries a `node` attribute (a
// node_uuid listed in the diagram's `runtime_nodes`). Network communication
// is explicit: the diagram places a sink element on the producing node and a
// source element with the same `stream_id` on each consuming node (NetSink /
// NetSource, NetFrameSink / NetFrameSource, NetArraySink / NetArraySource).
// Deployment never inserts network communication: a connection between
// elements on different nodes is refused (tools/update_diagrams.py migrates
// diagrams that still have such connections or a `streams` list). Every node
// receives the whole diagram and runs its own part (extract_node_schema).
//
// StreamDescriptor below is the wire protocol's stream descriptor (section
// 12.1 item 1, descriptor fixtures); deployment no longer derives one from a
// diagram.

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <boost/json.hpp>

#include "s7/rate.hpp"
#include "s7/element_registry.hpp"
#include "s7/signal_types.hpp"
#include "s7/stream_protocol.hpp"
#include "s7/transport.hpp"

namespace s7::deployment {

struct RuntimeNode {
    std::string node_uuid;
    std::string name;
    std::string endpoint; // control URL; also data URL in shared-listener mode
    std::string data_endpoint{}; // optional independent data listener
    std::string data_security{}; // with data_endpoint: "mtls" or "trusted_plaintext"
};

struct StreamEndpoint {
    std::string node_uuid;
    std::string element;
    std::size_t port{};

    bool operator==(const StreamEndpoint&) const = default;
};

struct TimestampDeclaration {
    wire::TimestampRole role{wire::TimestampRole::ModelTime};
    std::string clock_domain;

    bool operator==(const TimestampDeclaration&) const = default;
};

struct StreamDescriptor {
    wire::StreamId stream_id{};
    StreamEndpoint producer;
    std::vector<StreamEndpoint> consumers;
    SignalType data_type{SignalType::F64};
    std::uint32_t max_elements_per_packet{1024};
    std::uint32_t max_batch_latency_ms{10};
    std::uint32_t send_log_max_packets{4096};
    std::uint32_t max_block_ms{2000};
    std::uint32_t max_wait_ms{2000};
    std::optional<stream::SampleRate> sample_rate;
    std::vector<TimestampDeclaration> timestamps; // at least one, ascending role
    std::optional<std::uint32_t> max_latency_ms;  // consumers count later packets as LATE
};

// The diagram's model-time step (`dt`, seconds, in ns); nothing if it has
// none. Throws std::invalid_argument if `dt` is not a positive number of at
// least 1 ns.
[[nodiscard]] auto model_time_step_ns(const boost::json::object& diagram) -> std::optional<std::int64_t>;
// The same `dt` as an exact rational rate (Rate::from_seconds), the model-time
// base of every node. The ns step above is rounded and only paces real time.
[[nodiscard]] auto model_time_rate(const boost::json::object& diagram) -> std::optional<Rate>;

[[nodiscard]] auto parse_runtime_nodes(const boost::json::object& diagram) -> std::vector<RuntimeNode>;
// Stream descriptors (wire protocol section 12.1 item 1) listed under
// `streams` in a JSON object. Throws std::invalid_argument on a malformed one.
[[nodiscard]] auto parse_streams(const boost::json::object& diagram) -> std::vector<StreamDescriptor>;
[[nodiscard]] auto to_json(const StreamDescriptor& stream) -> boost::json::object;

// The diagram's runtime schema (its `schema` object; a bare schema is
// accepted too).
[[nodiscard]] auto diagram_schema(const boost::json::object& diagram) -> const boost::json::object&;

// The nodes elements are placed on, in order of first appearance.
[[nodiscard]] auto placed_nodes(const boost::json::object& diagram) -> std::vector<std::string>;

// Output port types of an element of the diagram's schema (from type
// inference over the whole schema); nothing if unknown.
using OutputTypeLookup = std::function<std::optional<SignalType>(const std::string& element, std::size_t port)>;

// Before deploying (Studio, s7ctl): every element is placed on a listed node,
// no connection crosses nodes, the diagram has no `streams` list (generated
// stream ends are gone; tools/update_diagrams.py migrates), and the explicit
// boundaries pair consistently. Returns the problems found; changes nothing.
[[nodiscard]] auto check_network_boundaries(const boost::json::object& diagram) -> std::vector<std::string>;

// An explicit editing action, never part of deployment (Studio's "Insert
// network boundary", s7ctl insert-boundaries, tools/update_diagrams.py):
// replaces connections between elements on different nodes -- all of them, or
// those `selected` accepts -- by explicit boundary pairs. Per producing output
// port: one NetSink on its node and one NetSource with the same new stream_id
// on each consuming node, typed with the port's type (from `output_type`).
// With the diagram's dt the stream is sampled at exactly 1 / dt and stamped
// with MODEL_TIME, otherwise with the producer's PROCESSING_TIME. A `streams`
// list saved by an earlier version is consumed: a producing port keeps its
// stream's id and settings. The new elements are placed on their nodes but
// get no Studio layout. On any error the diagram is unchanged.
struct BoundaryInsertion {
    std::vector<std::string> errors;
    std::vector<std::string> inserted; // ids of the new elements, sinks first
};
using ConnectionFilter = std::function<bool(const std::string& from_element, std::size_t from_port,
                                            const std::string& to_element, std::size_t to_port)>;
[[nodiscard]] auto insert_network_boundaries(boost::json::object& diagram, const OutputTypeLookup& output_type,
                                             const ConnectionFilter& selected = {}) -> BoundaryInsertion;

// Validate the complete flattened graph, then derive outgoing-first static
// orders over all node fragments and send-before-receive stream edges. Runs
// before any deployment request. Writes versioned causal_schedule metadata
// only on success; local diagrams retain their existing compiler scheduling.
// Initial distributed scope: one rate domain, no coupled numerical regions.
[[nodiscard]] auto plan_causal_schedule(boost::json::object& diagram,
    const ElementRegistry& registry = ElementRegistry::instance()) -> std::vector<std::string>;

// A node: its part of the diagram as a runtime schema: the elements placed on
// the node and the connections between them, with its explicit boundaries'
// producer_node / consumer_nodes set from their pairing. Nothing is added.
// Throws std::invalid_argument if a connection crosses nodes, the diagram has
// a `streams` list, or it is otherwise inconsistent.
[[nodiscard]] auto extract_node_schema(const boost::json::object& diagram, std::string_view node_uuid) -> boost::json::object;

// Explicit network boundaries (S7_Architecture_Overview.md, "Explicit Network
// Boundaries"): sink and source elements placed in the diagram -- NetSink /
// NetSource (packet streams of scalars), NetFrameSink / NetFrameSource
// (multichannel frames) and NetArraySink / NetArraySource (whole arrays).
enum class BoundaryKind { Packet, Frame, Array };
struct BoundaryEnd {
    std::string node_uuid;
    std::string element;
};
// One sink and the sources with its stream_id, on other nodes (at most one
// source per node). Their kind, pinned type, shape and packet settings agree.
// A sink's consumer_nodes and a source's producer_node are set by deployment:
// extract_node_schema writes the pairing's nodes there, overwriting any value.
struct BoundaryPair {
    wire::StreamId stream_id{};
    BoundaryKind kind{BoundaryKind::Packet};
    BoundaryEnd producer;
    std::vector<BoundaryEnd> consumers;
    std::optional<SignalType> type; // when an end pins it
    bool per_packet_timestamps{};   // packet pairs: timestamp roles without a sample_rate (TIMESTAMPS extension)
};
// The diagram's explicit boundary pairs. A boundary element whose partner is
// not in the diagram is an external stream and is not returned (the
// deployment neither connects nor schedules it). Throws std::invalid_argument
// for an inconsistent pairing, naming the elements.
[[nodiscard]] auto explicit_boundaries(const boost::json::object& diagram) -> std::vector<BoundaryPair>;

// Studio's local Run of a distributed diagram: one process, no network. Each
// complete boundary pair in `schema` (one sink and its sources with the same
// stream_id, of one kind) is replaced by direct connections, from what feeds
// the sink's input port k to what each source's output port k feeds: the
// values a lossless deployment delivers in the same step, since the causal
// schedule sends before it receives. Placement is ignored; a boundary element
// without a partner stays (an external stream). Deployment never uses this.
[[nodiscard]] auto local_equivalent(const boost::json::object& schema) -> boost::json::object;

// The nodes producing the streams this node consumes through its explicit
// boundaries (endpoint and expected identity): the data peers it connects to.
[[nodiscard]] auto producer_endpoints(const boost::json::object& diagram, std::string_view node_uuid)
    -> std::vector<transport::DataPeer>;

} // namespace s7::deployment

#endif // S7NET_INCLUDE_S7_DIAGRAM_DEPLOYMENT_HPP
