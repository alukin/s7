// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Lossless delivery rules of the stream protocol, with a simulated link.
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include <s7/stream_protocol.hpp>

namespace {

namespace stream = s7::stream;
namespace wire = s7::wire;
using s7::SignalType;
using std::chrono::milliseconds;

void expect(const bool condition, const std::string& what)
{
    if (!condition) {
        throw std::runtime_error("Check failed: " + what);
    }
}

stream::StreamConfig config(SignalType type, std::uint32_t per_packet, std::uint32_t log_packets)
{
    stream::StreamConfig c;
    c.stream_id = wire::parse_stream_id("0335c8e1-a3ab-4e8c-8b17-dc8170f5e370");
    c.type = type;
    c.max_elements_per_packet = per_packet;
    c.send_log_max_packets = log_packets;
    c.max_batch_latency = milliseconds(10);
    return c;
}

// Moves messages from producer to consumer; a reset loses what is in flight.
struct Link {
    stream::StreamProducer& producer;
    stream::StreamConsumer& consumer;
    std::string key{"consumer"};
    std::deque<std::vector<std::uint8_t>> in_flight;

    void connect()
    {
        const auto resume = consumer.resume_message();
        producer.resume(key, resume.stream_alias, resume.next_expected);
    }
    void reset()
    {
        in_flight.clear();
        producer.detach(key);
    }
    // Producer sends what it has; up to `deliver` messages arrive.
    void pump(stream::Clock::time_point now, std::size_t deliver = SIZE_MAX)
    {
        while (auto message = producer.next_message(key)) {
            in_flight.push_back(std::move(*message));
        }
        for (std::size_t n = 0; n < deliver && !in_flight.empty(); ++n) {
            consumer.on_packet(wire::decode_data_packet(in_flight.front()), now);
            in_flight.pop_front();
        }
    }
    void acknowledge(stream::Clock::time_point now)
    {
        if (const auto ack = consumer.ack_due(now)) {
            const auto bytes = wire::encode_control_message(*ack);
            const auto decoded = wire::decode_control_message(bytes);
            producer.acknowledge(key, decoded.next_expected);
        }
    }
};

std::vector<double> take_all(stream::StreamConsumer& consumer)
{
    std::vector<double> values(consumer.available());
    expect(consumer.take(values.data(), values.size()) == values.size(), "take everything available");
    return values;
}

void test_batching_and_delivery()
{
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(config(SignalType::F64, 4, 16), sequences);
    stream::StreamConsumer consumer(config(SignalType::F64, 4, 16), 7);
    Link link{producer, consumer};
    link.connect();

    const auto t0 = stream::Clock::now();
    std::vector<double> values{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    expect(producer.append(values.data(), values.size(), t0) == 10, "all elements accepted");
    expect(producer.stats().packets == 2, "two full packets sealed");
    expect(!producer.flush(t0 + milliseconds(5)), "partial batch waits for its latency");
    expect(producer.flush(t0 + milliseconds(10)), "partial batch flushed after max_batch_latency");
    link.pump(t0);
    expect(take_all(consumer) == values, "values arrive once and in order");

    // A duplicate (e.g. after replay) is discarded.
    wire::DataPacket again{SignalType::F64, 7, 0, {}, {}};
    const double one = 1;
    wire::encode_elements(SignalType::F64, &one, 1, again.payload);
    consumer.on_packet(again, t0);
    expect(consumer.stats().duplicates_discarded == 1 && consumer.available() == 0, "duplicate discarded");
    expect(consumer.fault_code() == stream::FaultCode::None, "duplicates are not faults");
}

void test_gap_and_type_mismatch()
{
    stream::StreamConsumer consumer(config(SignalType::F64, 4, 16), 1);
    wire::DataPacket packet{SignalType::F64, 1, 1, {}, {}};
    const double value = 1;
    wire::encode_elements(SignalType::F64, &value, 1, packet.payload);
    consumer.on_packet(packet, stream::Clock::now());
    expect(consumer.fault_code() == stream::FaultCode::SequenceGap, "a gap faults the stream");

    stream::StreamConsumer typed(config(SignalType::F64, 4, 16), 1);
    wire::DataPacket other{SignalType::F32, 1, 0, {}, {}};
    const float f = 1;
    wire::encode_elements(SignalType::F32, &f, 1, other.payload);
    typed.on_packet(other, stream::Clock::now());
    expect(typed.fault_code() == stream::FaultCode::TypeMismatch, "a packet of another type faults the stream");
}

void test_consumer_packet_limits()
{
    const auto now = stream::Clock::now();
    for (const auto type : {SignalType::CI12, SignalType::CI16, SignalType::C32}) {
        const auto c = config(type, 4, 16);
        for (const auto count : {1u, 4u}) {
            stream::StreamConsumer consumer(c, 1);
            wire::DataPacket packet;
            packet.type = type;
            packet.payload.resize(wire::payload_bytes(type, count));
            consumer.on_packet(wire::decode_data_packet(wire::encode_data_packet(packet)), now);
            expect(consumer.fault_code() == stream::FaultCode::None && consumer.available() == count,
                   "partial and exact-limit packets accepted");
        }
        for (const auto bytes : {std::size_t(0), std::size_t(1), wire::payload_bytes(type, 5)}) {
            stream::StreamConsumer consumer(c, 1);
            // Recovery must not take a malformed packet as its new position.
            consumer.fault(stream::FaultCode::SequenceGap);
            consumer.recover();
            wire::DataPacket packet;
            packet.type = type;
            packet.sequence = 99;
            packet.payload.resize(bytes);
            consumer.on_packet(packet, now);
            const auto stats = consumer.stats();
            expect(consumer.fault_code() == stream::FaultCode::MalformedPacket && stats.malformed == 1,
                   "invalid length/oversized packet faults before decoding");
            expect(consumer.available() == 0 && stats.packets == 0 && stats.elements == 0 &&
                       stats.next_expected == 0 && !consumer.ack_due(now + milliseconds(100)),
                   "rejected data changes neither delivery nor recovery/ACK position");
        }
    }
    auto c = config(SignalType::CI16, 100000, 16);
    stream::StreamConsumer large(c, 1);
    wire::DataPacket packet;
    packet.type = c.type;
    packet.payload.resize(wire::kMaxPayloadBytes + 4);
    large.on_packet(packet, now);
    expect(large.fault_code() == stream::FaultCode::MalformedPacket && large.available() == 0,
           "global payload limit also enforced for direct consumers");

    c = config(SignalType::CI16, 4, 16);
    c.timestamp_roles = {wire::TimestampRole::SourceTime};
    stream::StreamConsumer stamped(c, 1);
    packet.payload.resize(wire::payload_bytes(c.type, 2));
    packet.timestamps = {{wire::TimestampRole::SourceTime, 0}};
    stamped.on_packet(packet, now);
    expect(stamped.fault_code() == stream::FaultCode::MalformedPacket && stamped.stats().next_expected == 0,
           "explicit timestamp profile allows one element per packet");
}

void test_reconnect_replays_without_loss()
{
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(config(SignalType::I32, 1, 64), sequences);
    stream::StreamConsumer consumer(config(SignalType::I32, 1, 64), 3);
    Link link{producer, consumer};
    link.connect();
    const auto now = stream::Clock::now();

    for (std::int32_t v = 0; v < 6; ++v) {
        producer.append(&v, 1, now);
    }
    link.pump(now, 3); // packets 0..2 arrive, 3..5 are lost with the connection
    link.reset();
    expect(producer.stats().send_log_depth == 6, "nothing acknowledged yet: all packets retained");
    link.connect(); // RESUME from next_expected = 3
    link.pump(now);
    std::vector<std::int32_t> got(consumer.available());
    consumer.take(got.data(), got.size());
    expect(got == std::vector<std::int32_t>{0, 1, 2, 3, 4, 5}, "replay fills the loss exactly");
    expect(consumer.stats().duplicates_discarded == 0, "resume does not resend delivered packets");
}

void test_backpressure_and_acks()
{
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(config(SignalType::F64, 1, 3), sequences);
    stream::StreamConsumer consumer(config(SignalType::F64, 1, 3), 1);
    Link link{producer, consumer};
    link.connect();
    const auto now = stream::Clock::now();

    std::vector<double> values{1, 2, 3, 4, 5};
    const auto taken = producer.append(values.data(), values.size(), now);
    expect(taken == 3 && producer.log_full(), "a full send log stops new elements (backpressure)");
    link.pump(now);
    take_all(consumer);
    link.acknowledge(now); // nothing yet: neither 64 packets nor 50 ms
    expect(producer.log_full(), "ACK waits for 64 packets or 50 ms");
    link.acknowledge(now + milliseconds(50));
    expect(producer.stats().send_log_depth == 0, "acknowledged packets leave the log");
    expect(producer.append(values.data() + taken, 2, now) == 2, "room again after the ACK");
}

void test_retention_and_two_consumers()
{
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(config(SignalType::F64, 1, 64), sequences);
    stream::StreamConsumer fast(config(SignalType::F64, 1, 64), 1);
    stream::StreamConsumer slow(config(SignalType::F64, 1, 64), 2);
    Link a{producer, fast, "fast"};
    Link b{producer, slow, "slow"};
    a.connect();
    b.connect();
    const auto now = stream::Clock::now();
    for (int i = 0; i < 10; ++i) {
        const double v = i;
        producer.append(&v, 1, now);
    }
    a.pump(now);
    take_all(fast);
    a.acknowledge(now + milliseconds(50));
    expect(producer.stats().send_log_depth == 10, "the log keeps what the slow consumer has not acknowledged");

    b.pump(now, 4);
    b.reset(); // slow consumer disconnects; its packets stay
    b.connect();
    b.pump(now);
    expect(take_all(slow).size() == 10, "slow consumer resumes without loss");
    b.acknowledge(now + milliseconds(50));
    expect(producer.stats().send_log_depth == 0, "log trimmed once both acknowledged");
}

// A consumer that restarts without state resumes from 0 while another
// consumer still holds the log from 0: the replay is lossless (wire protocol
// 12.1 item 2) and the other consumer's ACKs must not trim it away.
void test_fresh_restart_on_fan_out()
{
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(config(SignalType::F64, 1, 64), sequences);
    stream::StreamConsumer fast(config(SignalType::F64, 1, 64), 1);
    stream::StreamConsumer slow(config(SignalType::F64, 1, 64), 2);
    Link a{producer, fast, "fast"};
    Link b{producer, slow, "slow"};
    a.connect();
    b.connect();
    const auto now = stream::Clock::now();
    for (int i = 0; i < 10; ++i) {
        const double v = i;
        producer.append(&v, 1, now);
    }
    a.pump(now);
    take_all(fast);
    a.acknowledge(now + milliseconds(50));

    a.reset();
    stream::StreamConsumer restarted(config(SignalType::F64, 1, 64), 1);
    Link fresh{producer, restarted, "fast"};
    fresh.connect(); // RESUME from 0
    b.pump(now);
    take_all(slow);
    b.acknowledge(now + milliseconds(50));
    expect(producer.stats().send_log_depth == 10, "retention follows the restarted consumer's replay position");
    fresh.pump(now);
    const auto replayed = take_all(restarted);
    expect(replayed.size() == 10 && replayed.front() == 0.0 && replayed.back() == 9.0, "restarted consumer replays the whole stream");
    expect(restarted.fault_code() == stream::FaultCode::None, "lossless replay does not fault");
    fresh.acknowledge(now + milliseconds(100));
    expect(producer.stats().send_log_depth == 0, "log trimmed once the restarted consumer acknowledged");
}

// A producer that sends more unacknowledged packets than the stream's send
// log allows ignores the window: the consumer refuses it rather than
// buffering without bound.
void test_consumer_refuses_window_violation()
{
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(config(SignalType::F64, 1, 8), sequences); // a peer with a larger window
    stream::StreamConsumer consumer(config(SignalType::F64, 1, 2), 1);
    Link link{producer, consumer};
    link.connect();
    const auto now = stream::Clock::now();
    for (int i = 0; i < 3; ++i) {
        const double v = i;
        producer.append(&v, 1, now);
    }
    link.pump(now);
    expect(consumer.fault_code() == stream::FaultCode::MalformedPacket, "a packet beyond the window faults the consumer");
    expect(consumer.available() == 2, "only the window was buffered");
}

void test_producer_restart_is_a_gap()
{
    const auto dir = std::filesystem::temp_directory_path() / ("s7-seq-test-" + std::to_string(std::random_device{}()));
    { // the store (and its background writer) ends before the directory is removed
        stream::FileSequenceStore sequences(dir);
        stream::StreamConsumer consumer(config(SignalType::F64, 1, 64), 1);
        const auto now = stream::Clock::now();
        {
            stream::StreamProducer first(config(SignalType::F64, 1, 64), sequences);
            Link link{first, consumer};
            link.connect();
            const double v = 1;
            sequences.await(first.config().stream_id, stream::kSequenceReservation);
            first.append(&v, 1, now);
            link.pump(now);
        }
        stream::StreamProducer restarted(config(SignalType::F64, 1, 64), sequences);
        expect(restarted.next_sequence() == stream::kSequenceReservation, "a restarted producer continues beyond its reservation");
        Link link{restarted, consumer};
        link.connect(); // RESUME from 1, which the restarted producer never had
        expect(restarted.fault_code() == stream::FaultCode::None, "a lost resume position does not fault the producer");
        expect(restarted.stats().lost_resumes == 1, "the lost position is counted");
        const double v = 2;
        sequences.await(restarted.config().stream_id, 2 * stream::kSequenceReservation);
        restarted.append(&v, 1, now);
        link.pump(now);
        expect(consumer.fault_code() == stream::FaultCode::SequenceGap, "the consumer faults on the gap");

        // RECOVER_STREAM on the consumer: it accepts the next packet as its new start.
        consumer.recover();
        restarted.append(&v, 1, now);
        link.pump(now);
        expect(consumer.fault_code() == stream::FaultCode::None && take_all(consumer) == std::vector<double>{1, 2}, "recovered consumer continues (the value before the restart, then the new start)");

        // A consumer ahead of the producer (sequence state lost) faults the stream.
        stream::StreamProducer behind(config(SignalType::F64, 1, 64), sequences);
        behind.resume("ahead", 1, behind.next_sequence() + 10);
        expect(behind.fault_code() == stream::FaultCode::StreamStateLost, "a resume beyond the producer is state loss");
    }
    std::filesystem::remove_all(dir);
}

// Random batching and random connection drops: every value exactly once, in order.
// The next sequence range is recorded in the background at half of the
// current one, so the graph thread does not wait for the fsync; a number is
// still used only once its range is durable, and a failed write is reported.
void test_reservation_ahead()
{
    struct DelayedStore final : stream::SequenceStore {
        std::uint64_t durable{}, requested{};
        std::uint64_t reserved_end(const wire::StreamId&) override { return durable; }
        void reserve(const wire::StreamId&, std::uint64_t end) override { durable = end; }
        void reserve_ahead(const wire::StreamId&, std::uint64_t end) override { requested = end; }
        bool reservation_ready(const wire::StreamId&, std::uint64_t end) override { return end <= durable; }
        std::uint64_t await(const wire::StreamId&, std::uint64_t end) override {
            expect(end <= durable, "a packet readiness check must never wait for an outstanding write");
            return durable;
        }
    } delayed;
    {
        auto c = config(SignalType::F64, 1, 2);
        stream::StreamProducer producer(c, delayed);
        const auto now = stream::Clock::now();
        const double values[]{1., 2.};
        expect(producer.append(values, 2, now) == 1, "one bounded pending packet during reservation");
        expect(producer.next_sequence() == 0 && !producer.flush(now, true), "no unreserved packet");
        delayed.durable = delayed.requested;
        expect(producer.flush(now) && producer.next_sequence() == 1, "full pending packet resumes without latency");
    }
    delayed.durable = delayed.requested = 0;
    stream::SequenceReservation pending(delayed, wire::random_stream_id());
    expect(!pending.ready(0), "hold the first packet until its range is durable");
    delayed.durable = delayed.requested;
    expect(pending.ready(0), "a completed reservation unblocks the packet");
    const auto dir = std::filesystem::temp_directory_path() / ("s7-seq-ahead-" + std::to_string(std::random_device{}()));
    const auto id = wire::random_stream_id();
    {
        stream::FileSequenceStore store(dir);
        stream::SequenceReservation reservation(store, id);
        expect(reservation.first() == 0, "a new stream starts at 0");
        const auto half = stream::kSequenceReservation / 2;
        for (std::uint64_t s = 0; s < half; ++s) reservation.cover(s);
        expect(store.await(id, stream::kSequenceReservation) == stream::kSequenceReservation, "the first range is durable");
        reservation.cover(half); // half used: the next range starts in the background
        expect(store.await(id, 2 * stream::kSequenceReservation) == 2 * stream::kSequenceReservation, "the next range is written ahead");
        for (std::uint64_t s = half + 1; s <= stream::kSequenceReservation + 1; ++s) reservation.cover(s);
        expect(stream::FileSequenceStore(dir).reserved_end(id) == 2 * stream::kSequenceReservation, "recorded in the file");
        store.reserve(id, 5);
        expect(store.reserved_end(id) == 2 * stream::kSequenceReservation, "a recorded end never decreases");
    }
    std::filesystem::remove_all(dir);

    // A write that fails (the directory replaced by a file) faults the producer at its first packet.
    {
        stream::FileSequenceStore store(dir);
        std::filesystem::remove_all(dir);
        std::ofstream(dir) << "not a directory";
        stream::SequenceReservation reservation(store, id);
        bool failed = false;
        try {
            reservation.cover(0);
        } catch (const std::runtime_error& ex) {
            failed = std::string(ex.what()).find("failed") != std::string::npos;
        }
        expect(failed, "a failed reservation write is reported to the producer");
    }
    std::filesystem::remove_all(dir);
}

void test_soak_i12()
{
    std::mt19937 random(12345);
    stream::MemorySequenceStore sequences;
    auto c = config(SignalType::I12, 7, 32);
    stream::StreamProducer producer(c, sequences);
    stream::StreamConsumer consumer(c, 9);
    Link link{producer, consumer};
    link.connect();
    auto now = stream::Clock::now();

    std::vector<std::int16_t> sent;
    std::vector<std::int16_t> received;
    std::uniform_int_distribution<int> value(-2048, 2047);
    std::uniform_int_distribution<int> burst(1, 20);
    std::uniform_int_distribution<int> chance(0, 99);
    while (sent.size() < 20000) {
        std::vector<std::int16_t> chunk(static_cast<std::size_t>(burst(random)));
        for (auto& v : chunk) {
            v = static_cast<std::int16_t>(value(random));
        }
        std::size_t offset = 0;
        while (offset < chunk.size()) {
            offset += producer.append(chunk.data() + offset, chunk.size() - offset, now);
            if (offset < chunk.size()) {
                // blocked: let the consumer catch up
                link.pump(now);
                std::vector<std::int16_t> out(consumer.available());
                consumer.take(out.data(), out.size());
                received.insert(received.end(), out.begin(), out.end());
                now += milliseconds(60);
                link.acknowledge(now);
            }
        }
        sent.insert(sent.end(), chunk.begin(), chunk.end());
        now += milliseconds(chance(random) < 50 ? 1 : 12);
        producer.flush(now);
        link.pump(now, static_cast<std::size_t>(burst(random)));
        if (chance(random) < 5) {
            link.reset();
            link.connect();
        }
        std::vector<std::int16_t> out(consumer.available());
        consumer.take(out.data(), out.size());
        received.insert(received.end(), out.begin(), out.end());
        link.acknowledge(now);
    }
    producer.flush(now, true);
    link.pump(now);
    std::vector<std::int16_t> out(consumer.available());
    consumer.take(out.data(), out.size());
    received.insert(received.end(), out.begin(), out.end());

    expect(consumer.fault_code() == stream::FaultCode::None && producer.fault_code() == stream::FaultCode::None,
           "no faults under reconnects");
    expect(received == sent, "20000 I12 values delivered exactly once and in order through reconnects (got " +
                                 std::to_string(received.size()) + ")");
}


// Explicit timestamps: one element per packet carrying exactly the declared
// roles; the consumer reports each element's times and faults on a packet
// with other roles.
void test_explicit_timestamps()
{
    auto c = config(SignalType::F64, 64, 16);
    c.timestamp_roles = {wire::TimestampRole::SourceTime, wire::TimestampRole::ProcessingTime};
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(c, sequences);
    stream::StreamConsumer consumer(c, 3);
    Link link{producer, consumer};
    link.connect();
    const auto t0 = stream::Clock::now();
    for (int i = 0; i < 3; ++i) {
        const double value = i;
        const std::vector<wire::TimestampRecord> times{{wire::TimestampRole::SourceTime, 1000 * i},
                                                       {wire::TimestampRole::ProcessingTime, 5000 + i}};
        expect(producer.append(&value, 1, t0, times) == 1, "one stamped element taken");
    }
    expect(producer.stats().packets == 3, "each stamped element is a packet of its own");
    bool rejected = false;
    try {
        const double value = 9;
        const std::vector<wire::TimestampRecord> wrong{{wire::TimestampRole::ProcessingTime, 1}};
        static_cast<void>(producer.append(&value, 1, t0, wrong));
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    expect(rejected, "the producer refuses times without the declared roles");
    link.pump(t0);
    for (int i = 0; i < 3; ++i) {
        double value = -1;
        std::vector<wire::TimestampRecord> times;
        expect(consumer.take(&value, 1, &times) == 1 && value == i, "element delivered");
        expect(times == std::vector<wire::TimestampRecord>{{wire::TimestampRole::SourceTime, 1000 * i},
                                                           {wire::TimestampRole::ProcessingTime, 5000 + i}},
               "its times delivered with it");
    }

    // A packet with another profile faults the stream.
    wire::DataPacket packet{SignalType::F64, 3, 3, {{wire::TimestampRole::ModelTime, 0}}, {}};
    const double value = 1;
    wire::encode_elements(SignalType::F64, &value, 1, packet.payload);
    consumer.on_packet(packet, t0);
    expect(consumer.fault_code() == stream::FaultCode::TimestampProfileMismatch, "other roles: TIMESTAMP_PROFILE_MISMATCH");
    expect(stream::to_string(consumer.fault_code()) == "TIMESTAMP_PROFILE_MISMATCH", "reported by its code");

    stream::StreamConsumer uniform(config(SignalType::F64, 4, 16), 1);
    wire::DataPacket stamped{SignalType::F64, 1, 0, {{wire::TimestampRole::ProcessingTime, 0}}, {}};
    wire::encode_elements(SignalType::F64, &value, 1, stamped.payload);
    uniform.on_packet(stamped, t0);
    expect(uniform.fault_code() == stream::FaultCode::TimestampProfileMismatch, "records on a stream without explicit timestamps");
}

// A uniformly sampled stream carries no timestamps: element n has time n / rate.
void test_derived_timestamps()
{
    auto c = config(SignalType::F64, 4, 16);
    c.sample_rate = stream::SampleRate{48000, 1};
    c.timestamp_roles = {wire::TimestampRole::ModelTime};
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(c, sequences);
    stream::StreamConsumer consumer(c, 1);
    Link link{producer, consumer};
    link.connect();
    const auto t0 = stream::Clock::now();
    std::vector<double> values(10, 1.0);
    expect(producer.append(values.data(), values.size(), t0) == 10, "batched as usual");
    producer.flush(t0, true);
    link.pump(t0);
    std::vector<double> out(3);
    std::vector<wire::TimestampRecord> times;
    expect(consumer.take(out.data(), 3, &times) == 3 && times == std::vector<wire::TimestampRecord>{{wire::TimestampRole::ModelTime, 0}},
           "element 0 at 0 ns");
    expect(consumer.take(out.data(), 3, &times) == 3 &&
               times == std::vector<wire::TimestampRecord>{{wire::TimestampRole::ModelTime, 62'500}},
           "element 3 at 3 / 48000 s");
    expect(stream::element_time_ns(stream::SampleRate{1, 3}, 1'000'000'000'000) == std::numeric_limits<std::int64_t>::max(),
           "a time beyond the i64 range saturates");
    expect(stream::element_time_ns(stream::SampleRate{1'000'000'000, 1}, 4'000'000'000'000'000'000) == 4'000'000'000'000'000'000,
           "no overflow in the intermediate product");
    expect(stream::element_time_ns(stream::SampleRate{3, 1}, 1) == 333'333'333, "rounded toward zero");

    // A recovery of a healthy stream changes nothing (a repeated RECOVER_STREAM).
    consumer.recover();
    expect(consumer.take(out.data(), 1, &times) == 1 && times == std::vector<wire::TimestampRecord>{{wire::TimestampRole::ModelTime, 125'000}},
           "times still known after recovering a healthy stream");

    // After a recovered fault the element count, and so the time, is unknown.
    consumer.fault(stream::FaultCode::Underrun);
    consumer.recover();
    expect(consumer.take(out.data(), 1, &times) == 1 && times.empty(), "no invented times after a recovery");
}


// End-to-end latency from SEND_TIME: statistics, the LATE limit, and no
// stamps from a producer whose clock is not synchronized.
void test_latency()
{
    auto c = config(SignalType::F64, 1, 256);
    c.max_latency = milliseconds(10);
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(c, sequences);
    stream::StreamConsumer consumer(c, 1);
    const auto resume = consumer.resume_message();
    producer.resume("k", resume.stream_alias, resume.next_expected);
    const auto t0 = stream::Clock::now();
    const double value = 1.0;
    // Latencies of 1, 2, 4, ... 512 ms, then 100 more of 1 ms.
    std::vector<std::int64_t> latencies;
    for (int i = 0; i < 10; ++i) {
        latencies.push_back((std::int64_t{1} << i) * 1'000'000);
    }
    latencies.insert(latencies.end(), 100, 1'000'000);
    std::size_t late = 0;
    for (const auto latency : latencies) {
        expect(producer.append(&value, 1, t0) == 1, "appended");
        const auto packet = wire::decode_data_packet(*producer.next_message("k"));
        expect(packet.send_time_ns.has_value(), "the producer stamps SEND_TIME");
        late += consumer.on_packet(packet, t0, *packet.send_time_ns + latency) ? 1 : 0;
    }
    const auto stats = consumer.latency();
    expect(stats.samples == 110 && stats.min_ns == 1'000'000 && stats.max_ns == 512'000'000 && stats.last_ns == 1'000'000,
           "min, max, last");
    expect(stats.late == 6 && late == 6, "16 to 512 ms are late for a 10 ms limit");
    expect(stats.p50_ns <= 2'048'000 && stats.p50_ns >= 1'000'000, "p50 about 1 ms: " + std::to_string(stats.p50_ns));
    expect(stats.p99_ns >= 256'000'000 && stats.p99_ns <= 512'000'000, "p99 among the slow ones: " + std::to_string(stats.p99_ns));
    expect(stats.mean_ns == (1023 + 100) * 1'000'000 / 110, "mean");

    auto tighter = c;
    tighter.max_latency = milliseconds(1);
    consumer.reconfigure(tighter);
    expect(producer.append(&value, 1, t0) == 1, "appended after reconfiguration");
    const auto next = wire::decode_data_packet(*producer.next_message("k"));
    expect(consumer.on_packet(next, t0, *next.send_time_ns + 2'000'000), "consumer uses the updated latency limit");

    // A duplicate adds no sample.
    const auto duplicate = wire::decode_data_packet(*[&] {
        producer.resume("k", resume.stream_alias, 0); // replays everything
        return producer.next_message("k");
    }());
    consumer.on_packet(duplicate, t0, *duplicate.send_time_ns);
    expect(consumer.latency().samples == 111, "duplicates are not measured");

    // Without a synchronized clock the producer sends no SEND_TIME.
    stream::StreamProducer unsynced(c, sequences);
    unsynced.set_stamp_send_time(false);
    unsynced.resume("k", 1, 0);
    expect(unsynced.append(&value, 1, t0) == 1, "appended");
    expect(!wire::decode_data_packet(*unsynced.next_message("k")).send_time_ns, "no SEND_TIME from an unsynchronized clock");
}

void test_extreme_send_times()
{
    for (auto [sent, received] : {std::pair{INT64_MIN, INT64_C(1)}, {INT64_MAX, INT64_C(-2)}}) {
        auto c = config(SignalType::F64, 1, 4);
        stream::StreamConsumer consumer(c, 1);
        wire::DataPacket packet; packet.type = c.type; packet.sequence = 0; packet.send_time_ns = sent;
        double value = 1; wire::encode_elements(c.type, &value, 1, packet.payload);
        consumer.on_packet(packet, stream::Clock::now(), received);
        expect(consumer.fault_code() == stream::FaultCode::MalformedPacket, "unrepresentable latency rejected");
        expect(consumer.stats().buffered_elements == 0, "invalid timestamp publishes no data");
    }
}

} // namespace

// Array streams (NetArraySink / NetArraySource): every packet holds whole
// arrays. A latency flush never seals part of an array, and a consumer
// treats a packet holding part of one as malformed.
void test_array_stream_packets()
{
    auto c = config(SignalType::F64, 8, 16);
    c.array_elements = 4; // arrays of 4 elements, 2 per packet
    stream::MemorySequenceStore sequences;
    stream::StreamProducer producer(c, sequences);
    stream::StreamConsumer consumer(c, 7);
    Link link{producer, consumer};
    link.connect();
    const auto t0 = stream::Clock::now();
    const std::vector<double> first{1, 2, 3, 4};
    expect(producer.append(first.data(), first.size(), t0) == 4, "one array accepted");
    expect(producer.flush(t0 + milliseconds(10)), "a whole array is flushed after max_batch_latency");
    // Part of an array (as after a backpressured publish) waits for its rest, whatever the latency.
    const std::vector<double> second{5, 6, 7, 8};
    expect(producer.append(second.data(), 2, t0 + milliseconds(11)) == 2, "half an array accepted");
    expect(!producer.flush(t0 + milliseconds(100)), "half an array is not sealed");
    expect(producer.append(second.data() + 2, 2, t0 + milliseconds(101)) == 2, "the rest accepted");
    expect(producer.flush(t0 + milliseconds(200)), "the completed array is flushed");
    link.pump(t0 + milliseconds(200));
    expect(take_all(consumer) == std::vector<double>{1, 2, 3, 4, 5, 6, 7, 8}, "whole arrays arrive in order");
    expect(consumer.fault_code() == stream::FaultCode::None, "no fault");

    // A packet with 6 elements (one and a half arrays) is malformed.
    wire::DataPacket partial{SignalType::F64, 7, 2, {}, {}};
    const std::vector<double> six{9, 10, 11, 12, 13, 14};
    wire::encode_elements(SignalType::F64, six.data(), six.size(), partial.payload);
    consumer.on_packet(partial, t0);
    expect(consumer.stats().malformed == 1 && consumer.available() == 0, "a packet with part of an array is refused");
}

int main()
try {
    test_batching_and_delivery();
    test_array_stream_packets();
    test_gap_and_type_mismatch();
    test_consumer_packet_limits();
    test_reconnect_replays_without_loss();
    test_backpressure_and_acks();
    test_retention_and_two_consumers();
    test_fresh_restart_on_fan_out();
    test_consumer_refuses_window_violation();
    test_producer_restart_is_a_gap();
    test_reservation_ahead();
    test_soak_i12();
    test_explicit_timestamps();
    test_derived_timestamps();
    test_latency();
    test_extreme_send_times();
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "s7transport stream protocol smoke: " << ex.what() << '\n';
    return 1;
}
