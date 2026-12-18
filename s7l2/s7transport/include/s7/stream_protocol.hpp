// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7TRANSPORT_INCLUDE_S7_STREAM_PROTOCOL_HPP
#define S7TRANSPORT_INCLUDE_S7_STREAM_PROTOCOL_HPP

// Lossless stream delivery (S7_Network_Wire_Protocol_v1.md, section 12.1,
// item 2), independent of any socket: the transport feeds these classes
// messages and time, and sends what they return.
//
// Producer: packs elements into packets (batching), numbers them, keeps them
// in a bounded send log until every attached consumer acknowledged them, and
// replays from a consumer's RESUME position. A full log is backpressure.
// Consumer: delivers each sequence exactly once and in order, discards
// duplicates, faults on a gap, and acknowledges what its graph consumed.

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "s7/wire_format.hpp"

namespace s7::stream {

using Clock = std::chrono::steady_clock;

enum class FaultCode : std::uint8_t {
    None,
    SequenceGap,       // packets are missing (e.g. producer restart)
    SendLogOverflow,   // backpressure lasted longer than max_block_ms
    StreamStateLost,   // a consumer cannot be resumed from the send log
    MalformedPacket,
    TypeMismatch,      // packet type differs from the stream's type
    Underrun,          // the consumer waited longer than max_wait_ms for data
    // Refused peers. Reported in a stream's recent faults; they do not stop
    // the stream (a peer cannot interrupt a stream it has no part in).
    TimestampProfileMismatch, // a packet's timestamp records differ from the stream's profile
    UnauthorizedProducer, // packets from a peer that is not the stream's producer node
    UnauthorizedConsumer, // a RESUME from a peer that is not one of the stream's consumer nodes
    ClockUnsynchronized,  // the node's clock lost synchronization: its UTC times are not comparable
    Late,                 // a packet arrived later than the stream's max_latency
    DeadlineMissed,    // the capture block expired before its return sample could be consumed
    Closed,            // local operation cancelled by close, never a wire fault
};

[[nodiscard]] std::string to_string(FaultCode code);

// Elements per second of a uniformly sampled stream (wire draft section 7.1).
struct SampleRate {
    std::uint64_t numerator{};
    std::uint64_t denominator{1};

    friend bool operator==(const SampleRate&, const SampleRate&) = default;
};

// Time of element `index` of a uniformly sampled stream starting at 0 ns:
// index / rate, in nanoseconds (rounded toward zero).
[[nodiscard]] std::int64_t element_time_ns(const SampleRate& rate, std::uint64_t index);

struct StreamConfig {
    wire::StreamId stream_id{};
    SignalType type{SignalType::F64};
    std::uint32_t max_elements_per_packet{1024};
    // An array stream (NetArraySink / NetArraySource): every value is this
    // many consecutive elements, and every packet holds whole values
    // (max_elements_per_packet is a multiple of it). 0: a stream of scalars.
    std::uint32_t array_elements{0};
    std::chrono::milliseconds max_batch_latency{10};
    std::uint32_t send_log_max_packets{4096};
    std::chrono::milliseconds max_block{2000};
    std::chrono::milliseconds max_wait{2000}; // consumer side: how long a step may wait for data
    // The nodes allowed at the other end (node UUIDs; empty: not checked).
    // A consumer accepts the stream only from producer_node; a producer
    // serves it only to consumer_nodes (wire draft sections 9 and 12.1 item 5).
    std::string producer_node;
    std::vector<std::string> consumer_nodes;
    // Timestamp profile (wire draft sections 6 and 7.1). With a sample_rate
    // the stream is uniformly sampled: packets carry no timestamps and the
    // element with index n has time n / sample_rate in each declared role.
    // Without one, every packet carries exactly the declared roles (ascending
    // role id) for its single element. No roles and no rate: an untimed
    // stream (tests).
    std::optional<SampleRate> sample_rate;
    std::vector<wire::TimestampRole> timestamp_roles;

    [[nodiscard]] bool explicit_timestamps() const { return !sample_rate && !timestamp_roles.empty(); }

    // Consumer: a packet whose latency (arrival minus SEND_TIME, both UTC)
    // exceeds this is counted late. Unset: not checked.
    std::optional<std::chrono::milliseconds> max_latency;
};

// End-to-end latency of a consumer stream: from the producer sealing a
// packet (SEND_TIME) to the consumer receiving it, over synchronized UTC
// clocks. Percentiles come from a log2 histogram of microseconds, so they
// are upper bounds within a factor of two.
struct LatencyStats {
    std::uint64_t samples{};
    std::int64_t min_ns{};
    std::int64_t max_ns{};
    std::int64_t mean_ns{};
    std::int64_t p50_ns{};
    std::int64_t p99_ns{};
    std::int64_t last_ns{};
    std::uint64_t late{}; // over max_latency
};

class LatencyHistogram {
public:
    // Returns whether the sample is late for the limit.
    bool add(std::int64_t latency_ns, std::optional<std::chrono::milliseconds> limit);
    [[nodiscard]] LatencyStats stats() const;

private:
    static constexpr std::size_t kBuckets = 40; // bucket k: latencies below 2^k microseconds
    std::array<std::uint64_t, kBuckets> counts_{};
    std::uint64_t samples_{};
    int128_t sum_ns_{};
    std::int64_t min_ns_{};
    std::int64_t max_ns_{};
    std::int64_t last_ns_{};
    std::uint64_t late_{};
};

// Durable sequence-range reservations (wire draft section 4): a producer never
// reuses a sequence number, even after a crash.
class SequenceStore {
public:
    virtual ~SequenceStore() = default;
    // End of the last reservation for the stream (0 if none).
    [[nodiscard]] virtual std::uint64_t reserved_end(const wire::StreamId& stream) = 0;
    // Durably records a new reservation end; returns only once it is safe.
    virtual void reserve(const wire::StreamId& stream, std::uint64_t end) = 0;
    // Starts recording `end` without waiting for it (the default records it at
    // once); await() then waits until it is durable.
    virtual void reserve_ahead(const wire::StreamId& stream, const std::uint64_t end) { reserve(stream, end); }
    // Waits until a reservation of at least `end`, started by reserve_ahead, is
    // durable, and returns the durable end. Throws if that write failed.
    // Synchronous stores finish in reserve_ahead. Async stores override this
    // predicate so an I/O thread never waits for its own producer to seal.
    virtual bool reservation_ready(const wire::StreamId&, std::uint64_t) { return true; }
    virtual std::uint64_t await(const wire::StreamId&, const std::uint64_t end) { return end; }
};

// A producer's durable sequence range (wire draft section 4), reserved ahead:
// when half of the current range is used, the next one is recorded in the
// background (SequenceStore::reserve_ahead), off the graph thread. A sequence
// number is used only once its range is durable, so a restart never reuses
// one; the producer waits only if it uses up a range before the next one has
// been written. Access is serialized by the owner (the stream table's lock).
class SequenceReservation {
public:
    SequenceReservation(SequenceStore& store, const wire::StreamId& stream);
    // The first sequence number to use: the end of the previous reservation.
    [[nodiscard]] std::uint64_t first() const { return first_; }
    // Makes `sequence` safe to use (waiting only as described above) and
    // starts the next range ahead when half of this one is used.
    void cover(std::uint64_t sequence);
    bool ready(std::uint64_t sequence);

private:
    SequenceStore& store_;
    wire::StreamId stream_;
    std::uint64_t first_{};
    std::uint64_t durable_end_{};
    std::uint64_t requested_end_{}; // 0: no reservation in flight
};

class MemorySequenceStore final : public SequenceStore {
public:
    std::uint64_t reserved_end(const wire::StreamId& stream) override;
    void reserve(const wire::StreamId& stream, std::uint64_t end) override;

private:
    std::unordered_map<std::string, std::uint64_t> ends_;
};

// <directory>/<stream_id>.seq, written to a temporary file, fsync'ed and renamed.
// reserve_ahead writes on the store's own thread (started on first use); a
// stream's recorded end never decreases. Safe to use from several threads.
class FileSequenceStore final : public SequenceStore {
public:
    explicit FileSequenceStore(std::filesystem::path directory);
    ~FileSequenceStore() override; // finishes the writes already started
    FileSequenceStore(const FileSequenceStore&) = delete;
    FileSequenceStore& operator=(const FileSequenceStore&) = delete;
    std::uint64_t reserved_end(const wire::StreamId& stream) override;
    void reserve(const wire::StreamId& stream, std::uint64_t end) override;
    void reserve_ahead(const wire::StreamId& stream, std::uint64_t end) override;
    bool reservation_ready(const wire::StreamId& stream, std::uint64_t end) override;
    std::uint64_t await(const wire::StreamId& stream, std::uint64_t end) override;

private:
    void write(const std::string& stream, std::uint64_t end);
    void run();

    std::filesystem::path directory_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::unordered_map<std::string, std::uint64_t> pending_; // stream -> end to write
    std::unordered_map<std::string, std::uint64_t> written_; // stream -> durable end
    std::unordered_map<std::string, std::string> failed_;    // stream -> error of its last write
    std::mutex write_mutex_;                                  // one file write at a time
    bool stopping_{};
    std::thread writer_;
};

inline constexpr std::uint64_t kSequenceReservation = 65536;
inline constexpr std::uint32_t kAckEveryPackets = 64;
inline constexpr std::chrono::milliseconds kAckInterval{50};

// A consumer's stable identity, chosen by the transport (the peer certificate
// over mTLS; one anonymous key over plain WebSocket). A disconnected consumer
// keeps its place: packets it has not acknowledged stay in the send log until
// it resumes.
using ConsumerKey = std::string;

struct ProducerStats {
    std::uint64_t packets{};
    std::uint64_t elements{};
    std::uint64_t replayed{};
    std::uint64_t lost_resumes{}; // RESUMEs from a position no longer in the log
    std::size_t send_log_depth{};
    std::chrono::milliseconds blocked_total{};
};

class StreamProducer {
public:
    StreamProducer(StreamConfig config, SequenceStore& sequences);

    [[nodiscard]] const StreamConfig& config() const { return config_; }

    void reconfigure(const StreamConfig& config);
    [[nodiscard]] bool pending_full() const {
        return pending_elements_ >= (config_.explicit_timestamps() ? 1u : config_.max_elements_per_packet);
    }

    // Appends elements (host storage of config().type). Sealed packets go to
    // the send log. Returns how many elements were taken: fewer than `count`
    // when the send log is full (backpressure); the caller waits for acks and
    // retries, and calls fault(SendLogOverflow) after max_block.
    // A stream with explicit timestamps takes one element at a time, with
    // `times` holding exactly its declared roles, and seals it as a packet of
    // its own; other streams take no times. Throws std::invalid_argument
    // otherwise.
    std::size_t append(const void* elements, std::size_t count, Clock::time_point now,
                       std::span<const wire::TimestampRecord> times = {});
    // Seals the pending partial packet if its oldest element waited
    // max_batch_latency (or always with force). Returns whether it sealed one.
    bool flush(Clock::time_point now, bool force = false);
    [[nodiscard]] std::optional<Clock::time_point> flush_deadline() const;

    // RESUME from a consumer: start transmitting at next_expected. A position
    // older than the log starts at the oldest logged packet (the consumer
    // faults on the gap); a position beyond next_sequence() faults the stream
    // (StreamStateLost).
    void resume(const ConsumerKey& consumer, std::uint32_t alias, std::uint64_t next_expected);
    void detach(const ConsumerKey& consumer);
    // Drops a consumer that is no longer configured (a redeploy moved the
    // stream elsewhere): its position stops holding the send log and it is
    // sent nothing more. A later RESUME from it starts a new position.
    void forget(const ConsumerKey& consumer);
    void acknowledge(const ConsumerKey& consumer, std::uint64_t next_expected);

    // The next encoded packet for the consumer, or nothing if it is up to date.
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> next_message(const ConsumerKey& consumer);

    void fault(FaultCode code);
    // Whether sealed packets carry SEND_TIME (only while this node's clock is
    // synchronized; default on).
    void set_stamp_send_time(bool stamp) { stamp_send_time_ = stamp; }
    // RECOVER_STREAM: clears the fault; sending resumes.
    void recover() { fault_ = FaultCode::None; }
    [[nodiscard]] FaultCode fault_code() const { return fault_; }
    [[nodiscard]] bool log_full() const;
    [[nodiscard]] std::uint64_t next_sequence() const { return next_sequence_; }
    [[nodiscard]] ProducerStats stats() const;
    void add_blocked_time(std::chrono::milliseconds blocked) { blocked_total_ += blocked; }

private:
    struct LoggedPacket {
        std::uint64_t sequence{};
        std::optional<std::int64_t> send_time_ns;
        std::vector<wire::TimestampRecord> timestamps;
        std::vector<std::uint8_t> payload;
    };
    struct Consumer {
        std::uint32_t alias{};
        std::uint64_t next_to_send{};
        std::uint64_t acknowledged{};
        bool attached{};
    };

    bool seal();
    void trim();

    StreamConfig config_;
    SequenceReservation reservation_;
    std::uint64_t next_sequence_{};
    std::deque<LoggedPacket> log_; // contiguous sequences
    std::unordered_map<ConsumerKey, Consumer> consumers_;
    std::vector<std::uint8_t> pending_; // host storage of the open packet's elements
    std::vector<wire::TimestampRecord> pending_times_;
    bool stamp_send_time_{true};
    std::size_t pending_elements_{};
    std::optional<Clock::time_point> pending_since_;
    FaultCode fault_{FaultCode::None};
    std::uint64_t packets_{};
    std::uint64_t elements_{};
    std::uint64_t replayed_{};
    std::uint64_t lost_resumes_{};
    std::chrono::milliseconds blocked_total_{};
};

struct ConsumerStats {
    std::uint64_t packets{};
    std::uint64_t elements{}; // delivered to the graph
    std::uint64_t duplicates_discarded{};
    std::uint64_t malformed{};
    std::uint64_t next_expected{};
    std::size_t buffered_elements{};
};

class StreamConsumer {
public:
    StreamConsumer(StreamConfig config, std::uint32_t alias);

    void reconfigure(const StreamConfig& config);
    [[nodiscard]] const StreamConfig& config() const { return config_; }
    [[nodiscard]] std::uint32_t alias() const { return alias_; }

    // Sent after every (re)connect.
    [[nodiscard]] wire::ControlMessage resume_message() const;

    // A packet for this stream: delivered in order, duplicate discarded, or a
    // gap / type mismatch, which faults the stream. A delivered packet with
    // SEND_TIME adds a latency sample (received_utc_ns: arrival time, default
    // now); returns whether it was late.
    bool on_packet(const wire::DataPacket& packet, Clock::time_point now, std::optional<std::int64_t> received_utc_ns = {});
    void on_malformed();

    // Elements available to the graph, and taking them (host storage).
    [[nodiscard]] std::size_t available() const { return buffered_elements_; }
    // first_times, if given, receives the times of the first element taken:
    // its packet's records (explicit timestamps) or the times derived from the
    // sample rate; empty when unknown (an untimed stream, an element inside a
    // multi-element packet with explicit timestamps, or a uniformly sampled
    // stream after a recovered fault, whose element count is no longer known).
    std::size_t take(void* out, std::size_t max_count, std::vector<wire::TimestampRecord>* first_times = nullptr);

    // An ACK when 64 packets were consumed or 50 ms passed since the last one
    // while something new was consumed.
    [[nodiscard]] std::optional<wire::ControlMessage> ack_due(Clock::time_point now);

    // Immediate consumption ACK, for a local endpoint without an ACK timer.
    // Never acknowledges receipt or a partially consumed packet. Uses actual
    // monotonic time so later timed ACK decisions do not inherit a future clock.
    [[nodiscard]] std::optional<wire::ControlMessage> ack_now(Clock::time_point now);

    void fault(FaultCode code);
    // RECOVER_STREAM: clears the fault and accepts the next packet received as
    // the new start (the data lost in the fault stays lost and reported).
    // Nothing happens to a stream without a fault.
    void recover();
    [[nodiscard]] FaultCode fault_code() const { return fault_; }
    [[nodiscard]] ConsumerStats stats() const;
    [[nodiscard]] LatencyStats latency() const { return latency_.stats(); }

private:
    struct BufferedPacket {
        std::uint64_t sequence{};
        std::vector<std::uint8_t> values; // host storage of the decoded elements
        std::vector<wire::TimestampRecord> timestamps;
        std::size_t elements{};
        std::size_t consumed{};
    };

    StreamConfig config_;
    std::uint32_t alias_;
    std::uint64_t next_expected_{};  // next sequence to accept
    std::uint64_t consumed_up_to_{}; // every packet before this was fully taken by the graph
    std::uint64_t acked_up_to_{};
    std::deque<BufferedPacket> buffer_;
    std::size_t buffered_elements_{};
    std::uint32_t consumed_since_ack_{};
    Clock::time_point last_ack_{};
    FaultCode fault_{FaultCode::None};
    bool restart_at_next_{false};
    bool element_count_known_{true}; // false after a recovered fault
    LatencyHistogram latency_;
    std::uint64_t packets_{};
    std::uint64_t elements_{};
    std::uint64_t duplicates_{};
    std::uint64_t malformed_{};
};

} // namespace s7::stream

#endif // S7TRANSPORT_INCLUDE_S7_STREAM_PROTOCOL_HPP
