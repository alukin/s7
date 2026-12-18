// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <s7/transport.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <future>
#include <thread>
#include <stdexcept>

using namespace s7;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

void test_ack_policy()
{
    stream::StreamConfig config;
    stream::StreamConsumer consumer(config, 7);
    const auto now = stream::Clock::now();
    check(!consumer.ack_now(now), "empty stream ACKed");
    wire::DataPacket packet{};
    packet.type = SignalType::F64;
    packet.stream_alias = 7;
    const double inputs[]{1, 2};
    wire::encode_elements(SignalType::F64, inputs, 2, packet.payload);
    consumer.on_packet(packet, now);
    check(!consumer.ack_now(now), "receipt ACKed before consumption");
    double value = 0;
    check(consumer.take(&value, 1) == 1 && value == 1, "partial consumption");
    check(!consumer.ack_now(now), "partial packet ACKed");
    check(consumer.take(&value, 1) == 1 && value == 2, "remaining consumption");
    const auto ack = consumer.ack_now(now);
    check(ack && ack->next_expected == 1, "complete consumed packet not ACKed");
    check(!consumer.ack_now(now), "duplicate ACK without new consumption");
    packet.sequence = 1;
    consumer.on_packet(packet, now);
    double values[2];
    check(consumer.take(values, 2) == 2, "second packet consumption");
    check(!consumer.ack_due(now + stream::kAckInterval / 2), "network timer policy ACKed early");
    const auto due = consumer.ack_due(now + stream::kAckInterval);
    check(due && due->next_expected == 2, "network timer policy did not ACK at deadline");
    for (unsigned sequence = 2; sequence < 66; ++sequence) {
        packet.sequence = sequence;
        consumer.on_packet(packet, now + stream::kAckInterval);
        check(consumer.take(values, 2) == 2, "count-trigger packet consumption");
        const auto counted = consumer.ack_due(now + stream::kAckInterval);
        if (sequence < 65) check(!counted, "network count policy ACKed before 64 packets");
        else check(counted && counted->next_expected == 66, "network count policy missed 64 packets");
    }
}

void test_stereo_capture_block(std::uint32_t window_packets)
{
    transport::InMemoryRuntimeNetEndpoint endpoint;
    transport::FrameStreamConfig config;
    auto& d = config.descriptor;
    d.stream_id = wire::parse_stream_id("f4962849-aca4-407a-97f3-3847a9983992");
    d.type = SignalType::I16;
    d.channels = {"left", "right"};
    d.frame_rate = {48000, 1};
    d.max_frames_per_packet = 64;
    d.window_packets = window_packets;
    d.window_frames = d.window_packets * d.max_frames_per_packet;
    config.max_block = std::chrono::milliseconds(50);
    const auto tx = endpoint.open_frame_producer(config);
    const auto rx = endpoint.open_frame_consumer(config);

    // One device read spans two full packets and a final one-frame packet.
    std::array<std::int16_t, 2 * 129> input{}, output{};
    for (int frame = 0; frame < 129; ++frame) {
        input[2 * frame] = frame;
        input[2 * frame + 1] = -frame - 1;
    }
    const auto sent = endpoint.publish_frames(tx, input.data(), 129);
    check(sent.frames == 129 && sent.status == frames::Status::Ok,
          "multi-packet audio write stalled despite available packet credit");
    std::size_t offset = 0;
    for (const std::size_t count : {64, 64, 1}) {
        const auto received = endpoint.receive_frames(rx, output.data() + 2 * offset, count);
        check(received.frames == count && received.status == frames::Status::Ok,
              "capture block lost a packet or its final frame");
        offset += count;
    }
    check(input == output, "capture block changed stereo samples or channel order");
    for (const auto& status : endpoint.stream_statuses())
        check(status.packets == 3 && status.elements == input.size(), "incorrect audio packet or sample count");

    // Already queued data and available send credit cannot extend a strict
    // block deadline. Neither direction may transfer one more stereo frame.
    check(endpoint.publish_frames(tx, input.data(), 1).frames == 1, "could not queue late audio");
    const auto expired = std::chrono::steady_clock::now();
    std::array<std::int16_t, 2> late_output{123, 456};
    const auto late_read = endpoint.receive_frames(rx, late_output.data(), 1, expired);
    check(late_read.status == frames::Status::DeadlineMissed && !late_read.frames &&
              late_output[0] == 123 && late_output[1] == 456, "queued audio played after its deadline");
    const auto late_write = endpoint.publish_frames(tx, input.data(), 1, expired);
    check(late_write.status == frames::Status::DeadlineMissed && !late_write.frames,
          "late producer used available credit");

    transport::InMemoryRuntimeNetEndpoint stalled;
    d.window_packets = 1;
    d.window_frames = 64;
    const auto limited = stalled.open_frame_producer(config);
    const auto blocked = stalled.publish_frames(limited, input.data(), 129);
    check(blocked.status == frames::Status::Backpressure && blocked.frames == 128,
          "a stalled reader must bound admission to one logged packet and one staging packet");

    // The graph can roll back and release its producer before the peer attaches.
    stalled.fault_frames(limited);
    stalled.fault_frames(limited);
    stalled.close_stream(limited);
    const auto reader = stalled.open_frame_consumer(config);
    output.fill(0);
    const auto prefix = stalled.receive_frames(reader, output.data(), 129);
    check(prefix.frames == 64 && std::equal(input.begin(), input.begin() + 128, output.begin()) &&
              prefix.status == frames::Status::ContinuityLost && !prefix.lost_frames,
          "released producer did not deliver the sealed prefix followed by its terminal fault");
    const auto after = stalled.receive_frames(reader, output.data(), 1);
    check(after.frames == 0 && after.status == frames::Status::ContinuityLost,
          "unsealed batch escaped rollback or terminal fault was lost");
    for (const auto& status : stalled.stream_statuses()) {
        if (status.role == transport::StreamRole::Producer)
            check(status.fault == stream::FaultCode::SendLogOverflow && status.send_log_depth == 0 &&
                      status.next_sequence == 2, "rollback replaced the first producer fault or duplicated its terminal");
    }
}

void test_scalar_reopen()
{
    using namespace std::chrono_literals;
    transport::InMemoryRuntimeNetEndpoint endpoint;
    stream::StreamConfig config;
    config.max_elements_per_packet = config.send_log_max_packets = 1;
    config.max_block = config.max_wait = 5s;
    config.sample_rate = stream::SampleRate{1000, 1};
    config.timestamp_roles = {wire::TimestampRole::ModelTime};
    auto producer = endpoint.open_producer(config);
    auto consumer = endpoint.open_consumer(config);
    const double sample = 42.;
    auto wait_for = [&](auto condition) {
        const auto deadline = stream::Clock::now()+2s;
        while (!condition() && stream::Clock::now() < deadline) std::this_thread::yield();
        check(condition(), "scalar operation did not reach its wait");
    };
    auto read = std::async(std::launch::async, [&endpoint, consumer] {
        double data[2]{};
        return endpoint.receive(consumer, data, 2);
    });
    endpoint.publish(producer, &sample, 1);
    wait_for([&] {
        for (const auto& s : endpoint.stream_statuses())
            if (s.role == transport::StreamRole::Producer) return s.send_log_depth == 0;
        return false;
    });
    endpoint.close_stream(consumer);
    auto changed = config;
    changed.sample_rate = stream::SampleRate{10000, 1};
    bool rejected = false;
    try { (void)endpoint.open_consumer(changed); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "changed sample rate silently resumed");
    const auto next = endpoint.open_consumer(config);
    endpoint.close_stream(consumer); // stale close cannot release a new owner's handle
    auto write = std::async(std::launch::async, [&endpoint, producer] {
        const double data[]{43., 44.};
        return endpoint.publish(producer, data, 2);
    });
    wait_for([&] {
        for (const auto& s : endpoint.stream_statuses())
            if (s.role == transport::StreamRole::Producer) return s.send_log_depth == 1;
        return false;
    });
    endpoint.close_stream(producer);
    rejected = false;
    try { (void)endpoint.open_producer(changed); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "changed producer timing silently resumed");
    const auto resumed = endpoint.open_producer(config);
    auto r = read.get();
    check(r.fault == stream::FaultCode::Closed && r.received == 1, "old waiter consumed a new owner's sample");
    auto w = write.get();
    check(w.fault == stream::FaultCode::Closed && w.accepted == 1, "closed producer kept sending");
    double output{};
    r = endpoint.receive(next, &output, 1);
    check(r.received == 1 && output == 43. && r.timestamps.at(0).nanoseconds == 1000000, "compatible replay changed");
    endpoint.publish(resumed, &sample, 1);
    check(endpoint.receive(next, &output, 1).received == 1 && output == sample, "resume after cancellation");
}

int main()
try {
    test_scalar_reopen();
    test_ack_policy();
    test_stereo_capture_block(3);
    // Wide LAN windows fit the default node budget at the declared packet size.
    test_stereo_capture_block(256);
    transport::InMemoryRuntimeNetEndpoint endpoint;
    stream::StreamConfig config;
    config.stream_id = wire::parse_stream_id("11111111-2222-4333-8444-555555555555");
    config.max_elements_per_packet = config.send_log_max_packets = 1;
    config.max_block = std::chrono::milliseconds(100);
    const auto producer = endpoint.open_producer(config);
    const auto consumer = endpoint.open_consumer(config);
    for (unsigned index = 0; index < 128; ++index) {
        const double input = index;
        const auto sent = endpoint.publish(producer, &input, 1);
        check(sent.accepted == 1 && sent.fault == stream::FaultCode::None, "one-packet producer lost progress");
        double output = -1;
        const auto received = endpoint.receive(consumer, &output, 1);
        check(received.received == 1 && received.fault == stream::FaultCode::None && output == input,
              "in-memory value/order mismatch");
        for (const auto& status : endpoint.stream_statuses())
            if (status.role == transport::StreamRole::Producer)
                check(status.send_log_depth == 0, "consumed packet still retains the sole local credit");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << "in-memory credit smoke: " << error.what() << '\n';
    return 1;
}
