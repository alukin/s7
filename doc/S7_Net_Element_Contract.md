# S7 Net Element Contract

## Status

Implemented MVP contract for the `s7net` boundary elements (`s7l2/s7net/include/s7/net.hpp`) and the runtime endpoint they use (`s7l2/s7transport/include/s7/transport.hpp`). The data protocol is [S7_Network_Wire_Protocol_v1.md](S7_Network_Wire_Protocol_v1.md).

---

## Purpose

`NetSink` and `NetSource` are the explicit network boundary of a graph: a `NetSink` on one node and a `NetSource` on another carry one typed stream, matched by `stream_id`.

Design rules:

- the elements do not own sockets or sessions; they use their node's `IRuntimeNetEndpoint`, which the runtime service creates and binds to every boundary element of a graph it builds (`bind_network_endpoint`), so several nodes in one process (Studio's documents) never share streams. `RuntimeNetContext` is only the process-wide fallback for tools and tests that build graphs themselves;
- a stream has exactly one wire type; nothing converts implicitly (use `Convert` before a `NetSink` or after a `NetSource`);
- no sample is dropped or invented: a stream that cannot keep its guarantee faults, and the step fails.

---

## Elements

Both elements are generic over the stream type `T` (all signal types). The type is inferred from the connected ports like any generic element, or pinned with `type`.

| Parameter | Default | Meaning |
|---|---|---|
| `stream_id` | (required) | UUID of the stream; the producer's `NetSink` and the consumer's `NetSource` use the same value |
| `max_elements_per_packet` | 1024 | Batch size limit |
| `max_batch_latency_ms` | 10 | A partial batch is sent after this delay |
| `send_log_max_packets` | 4096 | Producer: packets kept until every consumer acknowledged them |
| `max_block_ms` | 2000 | Producer: how long a step may block on a full send log before the stream faults (`SEND_LOG_OVERFLOW`) |
| `max_wait_ms` | 2000 | Consumer: how long a step may wait for data before the stream faults (`UNDERRUN`) |
| `producer_node` | Nil UUID | `NetSource`: the node UUID allowed to produce the stream. Set by deployment (read-only in Studio); the Nil UUID `00000000-0000-0000-0000-000000000000` means "not deployed yet" and is never a node |
| `consumer_nodes` | `[]` | `NetSink`: the node UUIDs allowed to consume the stream. Set by deployment (read-only in Studio) |
| `max_latency_ms` | (none) | `NetSource`: packets arriving later than this end to end are counted late (`LATE`) |
| `sample_rate` | (none) | `[numerator, denominator]` elements per second: a uniformly sampled stream, whose element times are derived |
| `timestamps` | (none) | Timestamp roles of the stream (`MODEL_TIME`, `SOURCE_TIME`, `PROCESSING_TIME`) |

A deployed diagram sets `producer_node` and `consumer_nodes` from the pairing of its explicitly placed boundaries (below), so each stream travels only between its configured nodes. A value in the diagram is ignored and overwritten (maintainer, 2026-11-29). Deployment generates no stream ends: a connection between elements on different nodes, and a `streams` list saved by an earlier version, are refused (2026-11-29). A boundary's timing is its own `sample_rate` / `timestamps`; `s7ctl insert-boundaries` and Studio's "Insert Network Boundary" set `sample_rate` = 1 / `dt` with `MODEL_TIME` for a diagram with a `dt`, otherwise `PROCESSING_TIME`. Studio's local Run deploys the diagram's part placed on Studio's embedded node (ADR-030): a `NetSink` there discards its input (the embedded node serves no data), and a `NetSource` there receives from its producer's deployed `NetSink` after Studio has checked that the producer runs it. A boundary is never turned into a wire.

**Explicit boundaries in a deployed diagram** (`S7_Architecture_Overview.md`, "Explicit Network Boundaries"; implemented 2026-11-29). The diagram places a sink on one node and a source with the same `stream_id` on each consumer node:
- **Pairing:** deployment pairs them (`s7net` `explicit_boundaries`, s7py `explicit_boundaries`). A pair has one sink and at most one source per node, all on different nodes than the sink. Kind, pinned `type`, `shape` and packet settings must agree, or the diagram is refused, naming the elements.
- **What deployment adds:** each consumer node's data connection to the sink's node (`producer_endpoints`), the pair's edge in the static causal schedule (ADR-027), and the capability checks before PREPARE. It inserts no element.
- **External streams:** a boundary whose partner is not in the diagram is neither connected nor scheduled.

**Array-valued wires: `NetArraySink` / `NetArraySource`** (implemented 2026-11-29). Same delivery, faults and recovery as `NetSink` / `NetSource`; the ports are array ports.

| Parameter | Default | Meaning |
|---|---|---|
| `type`, `shape` | `F32`, `[2]` | The array's element type and fixed extents (any rank); equal on both ends |
| `max_arrays_per_packet` | 1 | Whole arrays per packet |
| `execution_slots` | 3 | `NetArraySource`: preallocated output buffers (a `VectorDelay` downstream holds one for a step) |

The other parameters are those of `NetSink` / `NetSource`, except `max_elements_per_packet` and `timestamps`.
- **On the wire** (wire protocol v1): one array value is `element_count` consecutive elements, row-major.
- **Whole arrays per packet:** every packet holds whole arrays (`StreamConfig::array_elements`). A latency flush never seals part of an array, and a consumer counts a packet holding part of one as malformed.
- **Size limit in 0.2.0:** an array must fit one packet's payload (256 KiB), and a larger one is refused when the element is created. Splitting an array across packets is a 0.3.0 item.
- **Capability:** nodes advertise array streams in `NODE_INFO.data_protocol.array_streams: [1]`, and the deployment client refuses an array pair on a node without it. s7py, which has no array ports, does not advertise it.
- **Provenance:** a received array carries no source provenance.

**Timestamps.** With `sample_rate` no timestamps travel: element `n` has time `n / sample_rate` in each declared role. Without it, every packet carries one element and its times; a `NetSink` stamps `PROCESSING_TIME` from the system clock (UTC nanoseconds, clock domain `utc`) and refuses other roles without a sample rate. `NetSource::last_timestamps()` gives the times of the value it output last (empty when unknown: an untimed stream, or a uniformly sampled stream after a recovered fault, whose element count is no longer known). Neither declared roles nor a rate: an untimed stream (tests and hand-written schemas).

`NetSink` publishes its input value each step. `NetSource` outputs the next received value each step, waiting for it if necessary. The stream (handle) is opened lazily on the first step.

---

## Endpoint interface

```cpp
class IRuntimeNetEndpoint {
public:
    virtual auto open_producer(const stream::StreamConfig&) -> StreamHandle = 0;
    virtual auto open_consumer(const stream::StreamConfig&) -> StreamHandle = 0;
    virtual void close_stream(StreamHandle) = 0;
    virtual auto publish(StreamHandle, const void* elements, std::size_t count,
                         std::span<const wire::TimestampRecord> times = {}) -> PublishResult = 0;
    virtual auto receive(StreamHandle, void* elements, std::size_t count) -> ReceiveResult = 0;
    virtual auto stream_statuses() const -> std::vector<StreamStatus> = 0;
    virtual auto recover_stream(const wire::StreamId&) -> bool = 0;
    // ...
};
```

Elements are host storage of the stream type (`signal_storage_t<T>`). Implementations:

- `InMemoryRuntimeNetEndpoint`: producer and consumer in one process (tests; a node without a node certificate, such as Studio's embedded node before one is set);
- `BeastRuntimeNetEndpoint`: WebSocket / TLS (mTLS) connections, one `/data` and one `/control` connection per peer pair, all I/O on one Asio thread.

---

## Delivery semantics

- Exactly once and in order per stream while both processes run, across dropped connections: the producer keeps sent packets in its send log until the consumer acknowledges them, and a reconnecting consumer RESUMEs from the next sequence it expects.
- A consumer is identified by its peer certificate fingerprint over mTLS, or over plain WebSocket by the node UUID it announces in the handshake (`S7-Node` header; `BeastRuntimeNetEndpoint::set_node_uuid`, set by the runtime service), or as one anonymous consumer if it announces none. A disconnected consumer keeps its place in the send log.
- A stream with a `producer_node` is RESUMEd only on connections to that node, and its packets are accepted only there; a stream with `consumer_nodes` is served only to those nodes. A connection's peer node is the node identity of its verified certificate over mTLS, otherwise the announced or configured node.
- A process restart loses stream state. A restarted producer continues beyond its sequence reservation, so its consumers fault with `SEQUENCE_GAP`; a consumer whose resume position is no longer in the send log continues from the oldest logged packet and faults on that gap, without affecting other consumers.
- A full send log is backpressure: `publish` blocks, up to `max_block_ms`.
- One value (or array) per committed step, also when a failed step is retried (ADR-029, amended 2026-11-30): a `NetSink` / `NetArraySink` that sent in the failed attempt does not send again on the retry, and a `NetSource` / `NetArraySource` that received in it gives the retry the same value. The value already sent stands; when the retry would compute a different one (an element with private state stepped before the fault), the node reports the retry as inexact. Frame boundaries latch a fault instead.

## Faults

| Code | Cause |
|---|---|
| `SEQUENCE_GAP` | Packets missing (e.g. producer restart) |
| `SEND_LOG_OVERFLOW` | Backpressure longer than `max_block_ms` |
| `STREAM_STATE_LOST` | Producer: a consumer resumed beyond anything this producer assigned (its sequence state was lost) |
| `MALFORMED_PACKET` | A packet could not be decoded |
| `TYPE_MISMATCH` | A packet's type differs from the stream type |
| `TIMESTAMP_PROFILE_MISMATCH` | A packet's timestamp records differ from the stream's declared roles |
| `UNDERRUN` | No data within `max_wait_ms` |

Refused peers are recorded in the stream's recent faults and counted as `unauthorized`, but do not fault the stream:

| Code | Cause |
|---|---|
| `UNAUTHORIZED_PRODUCER` | Consumer: packets from a connection that is not to the stream's producer node (the connection is closed) |
| `UNAUTHORIZED_CONSUMER` | Producer: a `RESUME` from a node that is not one of the stream's consumer nodes (ignored) |
| `LATE` | Consumer: a packet's end-to-end latency exceeded `max_latency_ms` (at most once a second) |
| `CLOCK_UNSYNCHRONIZED` | The node's clock stopped being synchronized; its UTC times (and SEND_TIME) are not comparable until it is again |

A faulted stream makes its element's step throw (`<type> stream <id> faulted: <CODE>.`); the runtime stops stepping and keeps serving the control plane. Studio reads stream state with `GET_STREAM_STATUS` and clears a fault with `RECOVER_STREAM` (`S7_Control_Protocol_MVP.md`). After recovery a consumer accepts the next packet it receives as its new start; data lost in the fault stays lost and reported.

---

## Integration with Existing Architecture

This contract aligns with:

- explicit network boundary principle (`S7_Architecture_Overview.md`)
- distributed addressing (`DISTRIBUTED_ADDRESSING.md`)
- runtime orchestration (`S7_Runtime_Architecture.md`)
