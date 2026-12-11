// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Streams over real WebSocket connections (BeastRuntimeNetEndpoint): both
// directions, lossless resume across dropped TCP connections, two consumers
// with their own mTLS identities, TLS session resumption, malformed input and
// the inbound limit.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <source_location>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <boost/asio.hpp>
#include <openssl/ssl.h>

#include <s7/transport.hpp>
#include "../src/ack_queue.hpp"
#include "../src/quic_tls.hpp"
#include "../src/websocket_frames.hpp"
#include "s7/quic.h"

namespace {

namespace transport = s7::transport;
namespace stream = s7::stream;
namespace wire = s7::wire;
using boost::asio::ip::udp;
using std::chrono::milliseconds;

void expect(const bool condition, const std::string& what)
{
    if (!condition) {
        throw std::runtime_error("Check failed: " + what);
    }
}

bool wait_for(const std::function<bool()>& condition, const milliseconds timeout = milliseconds(5000))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (condition()) {
            return true;
        }
        std::this_thread::sleep_for(milliseconds(10));
    }
    return condition();
}

stream::StreamConfig config(const char* id)
{
    stream::StreamConfig c;
    c.stream_id = wire::parse_stream_id(id);
    c.type = s7::SignalType::F64;
    c.max_elements_per_packet = 64;
    c.max_batch_latency = milliseconds(5);
    c.send_log_max_packets = 256;
    c.max_block = milliseconds(15000);
    c.max_wait = milliseconds(15000);
    return c;
}

// Publishes 0..count-1 in chunks while the consumer reads them back; checks
// every value arrives exactly once and in order.
void transfer(transport::IRuntimeNetEndpoint& producer_endpoint, const transport::StreamHandle producer,
              const std::vector<std::pair<transport::IRuntimeNetEndpoint*, transport::StreamHandle>>& consumers,
              const std::size_t count, const std::function<void(std::size_t)>& on_progress = {},
              std::source_location caller = std::source_location::current())
{
    constexpr std::size_t kChunk = 100;
    std::vector<std::thread> readers;
    std::vector<std::string> failures(consumers.size());
    for (std::size_t c = 0; c < consumers.size(); ++c) {
        readers.emplace_back([&, c] {
            auto [endpoint, handle] = consumers[c];
            std::vector<double> chunk(kChunk);
            for (std::size_t base = 0; base < count; base += kChunk) {
                const auto result = endpoint->receive(handle, chunk.data(), chunk.size());
                if (result.fault != stream::FaultCode::None || result.received != kChunk) {
                    failures[c] = "consumer " + std::to_string(c) + " faulted at " + std::to_string(base) + ": " +
                                  stream::to_string(result.fault);
                    return;
                }
                for (std::size_t i = 0; i < kChunk; ++i) {
                    if (chunk[i] != static_cast<double>(base + i)) {
                        failures[c] = "consumer " + std::to_string(c) + " got " + std::to_string(chunk[i]) + " at " +
                                      std::to_string(base + i);
                        return;
                    }
                }
            }
        });
    }
    std::vector<double> chunk(kChunk);
    std::string publish_failure;
    for (std::size_t base = 0; base < count; base += kChunk) {
        for (std::size_t i = 0; i < kChunk; ++i) {
            chunk[i] = static_cast<double>(base + i);
        }
        const auto result = producer_endpoint.publish(producer, chunk.data(), chunk.size());
        if (result.fault != stream::FaultCode::None) {
            publish_failure = "publish faulted at " + std::to_string(base) + ": " + stream::to_string(result.fault);
            break;
        }
        if (on_progress) {
            on_progress(base + kChunk);
        }
    }
    for (auto& reader : readers) {
        reader.join();
    }
    expect(publish_failure.empty(), std::string(caller.function_name()) + ": " + publish_failure);
    for (const auto& failure : failures) {
        expect(failure.empty(), std::string(caller.function_name()) + ": " + failure);
    }
}

transport::TlsConfig tls_for(const char* name);

void test_both_directions()
{
    transport::BeastRuntimeNetEndpoint server;
    transport::BeastRuntimeNetEndpoint client;
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));

    // server -> client
    const auto down = config("1b0c4f7e-8d2a-4e6b-9a3c-5f1e2d3c4b5a");
    const auto down_producer = server.open_producer(down);
    const auto down_consumer = client.open_consumer(down);
    transfer(server, down_producer, {{&client, down_consumer}}, 20000);

    // client -> server
    const auto up = config("2c1d5a8f-9e3b-4f7c-8b4d-6a2f3e4d5c6b");
    const auto up_consumer = server.open_consumer(up);
    const auto up_producer = client.open_producer(up);
    transfer(client, up_producer, {{&server, up_consumer}}, 20000);

    const auto stats = client.stats();
    expect(stats.data_connections == 1 && stats.control_connections == 1, "client keeps one data and one control connection");
    for (const auto& status : server.stream_statuses()) {
        expect(status.fault == stream::FaultCode::None, "no stream faults");
    }
}

// Deliberately violate the receiver descriptor through an otherwise valid wire packet.
void test_stream_packet_limit_over_websocket()
{
    transport::BeastRuntimeNetEndpoint server, client;
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));
    auto producer_config = config("f35a043e-6319-4232-a9c4-c8a39975f511");
    producer_config.max_elements_per_packet = 2;
    auto consumer_config = producer_config;
    consumer_config.max_elements_per_packet = 1;
    const auto producer = server.open_producer(producer_config);
    client.open_consumer(consumer_config);
    const double values[] = {1, 2};
    expect(server.publish(producer, values, 2).fault == stream::FaultCode::None, "oversized test packet published");
    expect(wait_for([&] {
        return client.stream_statuses().front().fault == stream::FaultCode::MalformedPacket;
    }), "stream descriptor limit enforced after real wire decoding");
    const auto status = client.stream_statuses().front();
    expect(status.next_sequence == 0 && status.elements == 0 && status.buffered_elements == 0 && status.malformed == 1,
           "oversized wire packet is neither delivered nor acknowledged");
}

// A steady stream of one-element packets, one per millisecond, reaches the consumer at once:
// with Nagle's algorithm each small segment waits for the acknowledgement of the previous
// one, which the receiver delays.
void test_small_packets_are_not_delayed()
{
    transport::BeastRuntimeNetEndpoint server;
    transport::BeastRuntimeNetEndpoint client;
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));
    auto single = config("3d2e6b9f-0a4c-4d8e-9c5e-7b3f4e5d6c7a");
    single.max_elements_per_packet = 1; // every element is a packet of its own
    const auto producer = server.open_producer(single);
    const auto consumer = client.open_consumer(single);
    constexpr int kCount = 300;
    using Clock = std::chrono::steady_clock;
    std::vector<Clock::time_point> sent(kCount), arrived(kCount);
    std::thread reader([&] {
        for (int i = 0; i < kCount; ++i) {
            double got = -1;
            if (client.receive(consumer, &got, 1).fault != stream::FaultCode::None || got != i) {
                return;
            }
            arrived[i] = Clock::now();
        }
    });
    for (int i = 0; i < kCount; ++i) {
        const double value = i;
        sent[i] = Clock::now();
        expect(server.publish(producer, &value, 1).fault == stream::FaultCode::None, "published");
        std::this_thread::sleep_for(milliseconds(1));
    }
    reader.join();
    std::vector<double> delays_ms;
    for (int i = 50; i < kCount; ++i) { // the first packets warm the connection up
        expect(arrived[i] != Clock::time_point{}, "every value received in order");
        delays_ms.push_back(std::chrono::duration<double, std::milli>(arrived[i] - sent[i]).count());
    }
    std::sort(delays_ms.begin(), delays_ms.end());
    const auto median = delays_ms[delays_ms.size() / 2];
    expect(median < 5.0, "a one-element packet arrives within milliseconds: median " + std::to_string(median) + " ms");
}

void test_stalled_ack_queue()
{
    std::deque<transport::detail::SocketWrite> writes;
    constexpr std::size_t capacity = 3;
    std::uint64_t consumed = 1;
    auto enqueue = [&](std::uint32_t alias) {
        return transport::detail::queue_consumption_ack(writes, capacity, alias, [&] {
            return std::optional{wire::ControlMessage{wire::ControlKind::Ack, alias, consumed, {}}};
        });
    };
    for (unsigned i = 1; i <= capacity; ++i) expect(enqueue(i), "first ACK fits");
    for (; consumed < 1000; ++consumed)
        expect(!enqueue(1) && !enqueue(4), "stalled writer must bound pending credit");
    writes.pop_front();
    expect(!enqueue(2) && enqueue(1), "an outstanding ACK retains its FIFO position");
    expect(wire::decode_control_message(*writes.back().bytes).next_expected == consumed,
           "next ACK carries the latest consumption position");
}

void test_frame_credit_after_reconnect()
{
    transport::BeastRuntimeNetEndpoint server, client;
    const auto url = "wss://127.0.0.1:" + std::to_string(server.configure_server(0, tls_for("s7_runtime_node")));
    transport::FrameStreamConfig cfg;
    cfg.descriptor.max_frames_per_packet = cfg.descriptor.window_packets = cfg.descriptor.window_frames = 1;
    const auto producer = server.open_frame_producer(cfg);
    const auto consumer = client.open_frame_consumer(cfg);
    client.configure_client(url, tls_for("s7_runtime_node_b"));
    const float value = 1.0f;
    expect(server.publish_frames(producer, &value, 1).frames == 1, "publish final packet in window");
    expect(wait_for([&] { return client.stream_statuses().front().buffered_elements == 1; }), "packet admitted");
    client.configure_client(url, tls_for("s7_runtime_node_b"), false);
    expect(wait_for([&] { return !server.stats().data_connections; }), "data route disconnected");
    float received{};
    expect(client.receive_frames(consumer, &received, 1).frames == 1 && received == value, "consume disconnected prefix");
    expect(server.stream_statuses().front().send_log_depth == 1, "producer still needs consumption ACK");
    client.configure_client(url, tls_for("s7_runtime_node_b"));
    expect(wait_for([&] { return server.stream_statuses().front().send_log_depth == 0; }),
           "RESUME with no replay must restore credit without another packet");
}

void test_resume_across_dropped_connections()
{
    transport::BeastRuntimeNetEndpoint server;
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    int cuts = 0;
    transport::BeastRuntimeNetEndpoint client;
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));

    const auto c = config("3d2e6b9a-0f4c-4a8d-9c5e-7b3a4f5e6d7c");
    const auto producer = server.open_producer(c);
    const auto consumer = client.open_consumer(c);
    // Cut the TCP connections three times while data flows; the client
    // reconnects and RESUMEs, the producer replays from its send log.
    std::size_t next_cut = 15000;
    transfer(server, producer, {{&client, consumer}}, 60000, [&](const std::size_t published) {
        if (published >= next_cut && cuts < 3) {
            client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));
            ++cuts;
            next_cut += 15000;
        }
    });
    expect(cuts == 3, "connections were cut three times");
    const auto statuses = server.stream_statuses();
    expect(statuses.size() == 1 && statuses.front().replayed > 0, "the producer replayed after reconnects");
    expect(statuses.front().fault == stream::FaultCode::None, "no fault across reconnects");
}

// RECOVER_STREAM on a consumer RESUMEs from its position (wire protocol 12.1
// item 3): the packets it dropped while faulted are resent, and a producer
// whose send log they filled continues after its own recovery.
void test_recovered_consumer_resumes()
{
    transport::BeastRuntimeNetEndpoint server;
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    transport::BeastRuntimeNetEndpoint client;
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));
    auto c = config("5e4d3c2b-1a0f-4e9d-8c7b-6a5f4e3d2c1b");
    c.max_elements_per_packet = 1;
    c.max_batch_latency = milliseconds(1);
    c.send_log_max_packets = 8;
    c.max_block = milliseconds(300);
    c.max_wait = milliseconds(100);
    const auto producer = server.open_producer(c);
    const auto consumer = client.open_consumer(c);
    const auto publish = [&](const double v) { return server.publish(producer, &v, 1).fault; };
    double value = -1;
    for (int i = 0; i < 4; ++i) expect(publish(i) == stream::FaultCode::None, "published " + std::to_string(i));
    for (int i = 0; i < 4; ++i) {
        expect(client.receive(consumer, &value, 1).fault == stream::FaultCode::None && value == i, "received " + std::to_string(i));
    }
    expect(wait_for([&] { return server.stream_statuses().front().send_log_depth == 0; }), "the consumer acknowledged 0..3");
    // Nothing more arrives in time: the consumer underruns, and drops what comes meanwhile.
    expect(client.receive(consumer, &value, 1).fault == stream::FaultCode::Underrun, "the consumer underruns");
    // 4..11 fill the producer's log (8 packets) unacknowledged; 12 cannot be logged.
    for (int i = 4; i < 12; ++i) expect(publish(i) == stream::FaultCode::None, "logged " + std::to_string(i));
    expect(publish(12) == stream::FaultCode::SendLogOverflow, "the producer overflows");
    expect(wait_for([&] { return client.stream_statuses().front().packets == 4; }, milliseconds(200)),
           "the faulted consumer took nothing more");

    expect(client.recover_stream(c.stream_id) && server.recover_stream(c.stream_id), "both ends recovered");
    for (int i = 4; i < 12; ++i) {
        const auto result = client.receive(consumer, &value, 1);
        expect(result.fault == stream::FaultCode::None && value == i,
               "value " + std::to_string(i) + " resent after recovery (got " + std::to_string(value) + ")");
    }
    for (int i = 12; i < 40; ++i) {
        expect(publish(i) == stream::FaultCode::None, "published " + std::to_string(i) + " after recovery");
        expect(client.receive(consumer, &value, 1).fault == stream::FaultCode::None && value == i, "received " + std::to_string(i));
    }
}

void test_two_mtls_consumers()
{
    const auto certs = std::filesystem::path(S7_TEST_CERT_DIR);
    auto tls = [&](const char* name) {
        transport::TlsConfig t;
        t.enabled = true;
        t.cert_file = (certs / (std::string(name) + ".cert.pem")).string();
        t.key_file = (certs / (std::string(name) + ".key.pem")).string();
        t.ca_file = (certs / "s7_root_ca.cert.pem").string();
        return t;
    };
    transport::BeastRuntimeNetEndpoint server;
    const auto url = "wss://127.0.0.1:" + std::to_string(server.configure_server(0, tls("s7_runtime_node")));
    // Two consumers with distinct certificates: the producer tracks each one.
    transport::BeastRuntimeNetEndpoint first;
    transport::BeastRuntimeNetEndpoint second;
    first.configure_client(url, tls("s7_runtime_node"));
    second.configure_client(url, tls("s7_studio"));

    const auto c = config("4e3f7c0b-1a5d-4b9e-8d6f-8c4b5a6f7e8d");
    const auto producer = server.open_producer(c);
    const auto a = first.open_consumer(c);
    const auto b = second.open_consumer(c);
    transfer(server, producer, {{&first, a}, {&second, b}}, 10000);
    expect(server.stats().data_connections == 2, "two data connections");
}

// A minimal WebSocket client for hostile input.
// Completes QUIC's address validation and TLS handshake, leaving HTTP/3 CONNECT pending.
struct TlsClient {
    boost::asio::io_context io;
    udp::socket socket{io, udp::v4()};
    std::unique_ptr<SSL, decltype(&SSL_free)> session;
    TlsClient(SSL_CTX* ctx, uint16_t port, SSL_SESSION* ticket = nullptr)
        : session(SSL_new(ctx), SSL_free) {
        const udp::endpoint peer(boost::asio::ip::address_v4::loopback(), port);
        auto* ssl = session.get();
        expect(ssl && SSL_set_fd(ssl, static_cast<int>(socket.native_handle())) &&
               SSL_set1_initial_peer_addr(ssl, reinterpret_cast<const BIO_ADDR*>(peer.data())) &&
               SSL_set_blocking_mode(ssl, 0), "QUIC TLS setup");
        if (ticket) expect(SSL_set_session(ssl, ticket) == 1, "set resume ticket");
        expect(wait_for([&] { return SSL_connect(ssl) == 1; }), "QUIC TLS handshake");
    }
    ~TlsClient() {
        SSL_shutdown_ex(session.get(), SSL_SHUTDOWN_FLAG_RAPID | SSL_SHUTDOWN_FLAG_NO_STREAM_FLUSH, nullptr, 0);
    }
};

struct RawClient {
    std::unique_ptr<void, decltype(&s7q_close)> stream{nullptr, s7q_close};
    bool binary;
    explicit RawClient(uint16_t port, std::string path = "/data") : binary(path == "/data") {
        auto tls = tls_for("s7_studio");
        stream.reset(s7q_dial("127.0.0.1", port, path.c_str(), tls.ca_file.c_str(), tls.cert_file.c_str(), tls.key_file.c_str()));
        if (!stream) throw std::runtime_error(s7q_error());
        expect(wait_for([&] { auto status = s7q_step(stream.get()); if (status < 0 || status == 2) throw std::runtime_error("QUIC refused");
                return status == 1; }), "QUIC handshake timed out");
    }
    void write(boost::asio::const_buffer buf) {
        const auto bytes = transport::detail::ws_frame(true, binary ? 2 : 1,
            {static_cast<const uint8_t*>(buf.data()), buf.size()});
        expect(s7q_write(stream.get(), bytes.data(), bytes.size()) == 1, "raw write failed");
        expect(wait_for([&] { return s7q_step(stream.get()) == 1 && s7q_drained(stream.get()); }), "raw write timeout");
    }
    bool closed() {
        return wait_for([&] { const auto status = s7q_step(stream.get()); return status < 0 || status == 2; });
    }
};

void test_malformed_message_closes_connection()
{
    transport::BeastRuntimeNetEndpoint server;
    RawClient raw(server.configure_server(0, tls_for("s7_runtime_node")));
    const std::vector<std::uint8_t> garbage{0x01, 0x00, 0x05};
    raw.write(boost::asio::buffer(garbage));
    expect(raw.closed(), "the server closes a connection that sends a malformed message");
    expect(wait_for([&] { return server.stats().malformed_messages == 1; }), "malformed message counted");
    const auto errors = server.take_transport_errors();
    expect(!errors.empty() && errors.front().find("malformed") != std::string::npos, "malformed message reported");
}

void test_inbound_limit()
{
    transport::BeastRuntimeNetEndpoint server(transport::TransportLimits{.max_inbound_connections = 2});
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    transport::BeastRuntimeNetEndpoint client;
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b")); // control + data: the limit
    expect(wait_for([&] { return server.stats().data_connections + server.stats().control_connections == 2; }),
           "client connections registered");
    bool rejected = false;
    try {
        RawClient extra(port);
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    expect(rejected, "a connection beyond the inbound limit is refused");
    expect(server.stats().connections_rejected >= 1, "rejection counted");
}

// A peer that receives UDP but never answers the QUIC handshake must not
// hang configure_client (nor the endpoint's shutdown): the handshake is
// bounded by TransportLimits::handshake_timeout.
void test_silent_peer_handshake_times_out()
{
    boost::asio::io_context io;
    udp::socket silent(io, udp::endpoint(boost::asio::ip::make_address("127.0.0.1"), 0));
    const auto port = silent.local_endpoint().port();
    const auto started = std::chrono::steady_clock::now();
    bool failed = false;
    {
        transport::BeastRuntimeNetEndpoint client(transport::TransportLimits{.handshake_timeout = milliseconds(300)});
        try {
            client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));
        } catch (const std::exception&) {
            failed = true;
        }
    }
    expect(failed, "an unanswered handshake fails the first connection");
    expect(std::chrono::steady_clock::now() - started < std::chrono::seconds(5), "the handshake is bounded");
}

// Inbound handshakes still in progress count against the inbound limit, so
// silent unauthenticated sockets cannot pile up without bound.
void test_pending_handshakes_count_against_limit()
{
    transport::BeastRuntimeNetEndpoint server(
        transport::TransportLimits{.max_inbound_connections = 2, .handshake_timeout = std::chrono::seconds(2)});
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    auto ctx = transport::detail::quic_client_context(tls_for("s7_runtime_node_b"));
    auto first = std::make_unique<TlsClient>(ctx.get(), port);
    auto second = std::make_unique<TlsClient>(ctx.get(), port);
    bool refused = false;
    try { RawClient third(port); } catch (const std::runtime_error&) { refused = true; }
    expect(refused && server.stats().connections_rejected >= 1, "pending handshakes consume inbound slots");
    first.reset();
    second.reset();
    expect(wait_for([&] {
        try {
            RawClient client(port);
            return true;
        } catch (const std::runtime_error&) {
            return false;
        }
    }), "abandoned handshakes release their slots within the configured timeout");
}

// A redeployed graph closes its stream and the new graph opens it again: the
// stream continues where it was, on both ends.
void test_reopen_continues_stream()
{
    transport::BeastRuntimeNetEndpoint server;
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    transport::BeastRuntimeNetEndpoint client;
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"));
    const auto c = config("6a5b9e2d-3c7f-4d1a-8f0b-0e6d7c8b9a0f");

    auto producer = server.open_producer(c);
    auto consumer = client.open_consumer(c);
    std::vector<double> values(200);
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = static_cast<double>(i);
    }
    expect(server.publish(producer, values.data(), 100).fault == stream::FaultCode::None, "first half published");
    std::vector<double> got(50);
    expect(client.receive(consumer, got.data(), got.size()).received == 50, "first values received");

    // Both graphs are replaced; 50 values are still buffered at the consumer.
    server.close_stream(producer);
    client.close_stream(consumer);
    expect(server.stream_statuses().front().state == "closed", "a closed stream is reported");
    const auto previous = producer;
    producer = server.open_producer(c);
    expect(producer.value == previous.value, "reopening continues the same stream");
    bool opened_twice = false;
    try {
        static_cast<void>(server.open_producer(c));
    } catch (const std::invalid_argument&) {
        opened_twice = true;
    }
    expect(opened_twice, "an open stream cannot be opened twice");
    consumer = client.open_consumer(c);
    expect(server.publish(producer, values.data() + 100, 100).fault == stream::FaultCode::None, "second half published");
    std::vector<double> rest(150);
    expect(client.receive(consumer, rest.data(), rest.size()).received == 150, "the rest received");
    got.insert(got.end(), rest.begin(), rest.end());
    expect(got == values, "values continue across reopening, none lost or repeated");
}

// A redeploy that moves a stream's consumer to another node drops the old
// consumer: it is no longer served and its stale position does not pin the
// producer's send log (which would end in SEND_LOG_OVERFLOW).
void test_reopen_drops_removed_consumer()
{
    constexpr const char* kProducer = "11111111-2222-3333-4444-555555555555";
    constexpr const char* kOld = "33333333-4444-5555-6666-777777777777";
    constexpr const char* kNew = "22222222-3333-4444-5555-666666666666";
    transport::BeastRuntimeNetEndpoint producer_node;
    producer_node.set_node_uuid(kProducer);
    const auto url = "wss://127.0.0.1:" + std::to_string(producer_node.configure_server(0, tls_for("s7_runtime_node")));
    auto c = config("8d3f4a5b-6c7d-4e8f-9a01-b2c3d4e5f607");
    c.producer_node = kProducer;
    c.consumer_nodes = {kOld};
    auto producer = producer_node.open_producer(c);
    {
        transport::BeastRuntimeNetEndpoint old_node;
        old_node.set_node_uuid(kOld);
        old_node.set_data_peers({{url, kProducer}}, tls_for("s7_runtime_node_b"));
        static_cast<void>(old_node.open_consumer(c));
        expect(wait_for([&] { return producer_node.stats().data_connections == 1; }), "old consumer connected");
        std::this_thread::sleep_for(milliseconds(100)); // its RESUME arrives
    } // the old node goes away without acknowledging anything more
    const std::vector<double> values{1.0, 2.0, 3.0};
    expect(producer_node.publish(producer, values.data(), values.size()).fault == stream::FaultCode::None, "published");
    producer_node.close_stream(producer);
    c.consumer_nodes = {kNew};
    producer = producer_node.open_producer(c);
    transport::BeastRuntimeNetEndpoint new_node;
    new_node.set_node_uuid(kNew);
    new_node.set_data_peers({{url, kProducer}}, tls_for("s7_studio"));
    const auto consumer = new_node.open_consumer(c);
    std::vector<double> got(values.size());
    expect(new_node.receive(consumer, got.data(), got.size()).received == got.size() && got == values, "new consumer receives");
    expect(wait_for([&] { return producer_node.stream_statuses().front().send_log_depth == 0; }),
           "the removed consumer no longer pins the send log");
}

// Two nodes consuming from each other have two connections (each one's
// client connection and the other's data peer connection); every consumer
// still receives over exactly one of them, in order.
void test_mutual_streams_over_two_connections()
{
    transport::BeastRuntimeNetEndpoint a;
    transport::BeastRuntimeNetEndpoint b;
    const auto port_a = a.configure_server(0, tls_for("s7_runtime_node"));
    const auto port_b = b.configure_server(0, tls_for("s7_runtime_node_b"));
    b.configure_client("wss://127.0.0.1:" + std::to_string(port_a), tls_for("s7_runtime_node_b"));
    a.set_data_peers({{"wss://127.0.0.1:" + std::to_string(port_b), {}}}, tls_for("s7_runtime_node"));
    expect(wait_for([&] { return a.stats().data_connections == 2 && b.stats().data_connections == 2; }),
           "two data connections between the nodes");

    const auto x = config("7b6c0f3e-4d8a-4e2b-9a1c-1f7e8d9c0b1a");
    const auto y = config("8c7d1a4f-5e9b-4f3c-8b2d-2a8f9e0d1c2b");
    const auto x_producer = a.open_producer(x);
    const auto x_consumer = b.open_consumer(x);
    const auto y_producer = b.open_producer(y);
    const auto y_consumer = a.open_consumer(y);
    std::exception_ptr other_failure;
    std::thread other([&] {
        try {
            transfer(b, y_producer, {{&a, y_consumer}}, 20000);
        } catch (...) {
            other_failure = std::current_exception();
        }
    });
    try {
        transfer(a, x_producer, {{&b, x_consumer}}, 20000);
    } catch (...) {
        other.join();
        throw;
    }
    other.join();
    if (other_failure) {
        std::rethrow_exception(other_failure);
    }
    for (const auto* endpoint : {&a, &b}) {
        for (const auto& status : endpoint->stream_statuses()) {
            expect(status.fault == stream::FaultCode::None, "no faults with two connections");
            expect(status.duplicates_discarded < 2000, "the stream is not sent on both connections");
        }
    }
}

// A data peer that is down when configured is connected once it comes up.
void test_data_peer_retried()
{
    std::uint16_t port = 0;
    {
        transport::BeastRuntimeNetEndpoint probe;
        port = probe.configure_server(0, tls_for("s7_runtime_node")); // a free port, released again
    }
    transport::BeastRuntimeNetEndpoint consumer_node;
    consumer_node.set_data_peers({{"wss://127.0.0.1:" + std::to_string(port), {}}}, tls_for("s7_runtime_node_b"));
    const auto c = config("9d8e2b5a-6f0c-4a4d-8c3e-3b9a0f1e2d3c");
    const auto consumer = consumer_node.open_consumer(c);
    std::this_thread::sleep_for(milliseconds(300));
    transport::BeastRuntimeNetEndpoint producer_node;
    producer_node.configure_server(port, tls_for("s7_runtime_node"));
    const auto producer = producer_node.open_producer(c);
    transfer(producer_node, producer, {{&consumer_node, consumer}}, 1000);
    consumer_node.set_data_peers({});
    expect(wait_for([&] { return consumer_node.stats().data_connections == 0; }), "a removed data peer is disconnected");
    expect(wait_for([&] { return producer_node.stats().data_connections == 0; }, milliseconds(2000)),
           "the remote endpoint should observe CONNECTION_CLOSE before the QUIC idle timeout");
}

transport::TlsConfig tls_for(const char* name)
{
    const auto certs = std::filesystem::path(S7_TEST_CERT_DIR);
    transport::TlsConfig t;
    t.enabled = true;
    t.cert_file = (certs / (std::string(name) + ".cert.pem")).string();
    t.key_file = (certs / (std::string(name) + ".key.pem")).string();
    t.ca_file = (certs / "s7_root_ca.cert.pem").string();
    return t;
}

void test_separate_listeners()
{
    constexpr const char* producer_id = "11111111-2222-3333-4444-555555555555";
    constexpr const char* consumer_id = "33333333-4444-5555-6666-777777777777";
    for (const auto* address : {"127.0.0.1", "::1"}) {
        transport::BeastRuntimeNetEndpoint producer_node, consumer_node, studio;
        producer_node.set_node_uuid(producer_id);
        consumer_node.set_node_uuid(consumer_id);
        std::atomic<int> control_requests{0};
        producer_node.set_control_request_handler([&](const auto&, const auto&) {
            ++control_requests;
            return std::string{"{\"ok\":true}"};
        });
        const auto control_port = producer_node.configure_server(0, tls_for("s7_runtime_node"), "127.0.0.1",
                                                                 transport::ListenerChannels::Control);
        const auto data_port = producer_node.configure_data_server(0, tls_for("s7_runtime_node"), address);
        const auto control_url = "wss://127.0.0.1:" + std::to_string(control_port);
        const auto data_url = std::string("wss://") + (std::string(address) == "::1" ? "[::1]" : address) + ":" + std::to_string(data_port);
        expect(transport::parse_ws_url(data_url).host == address, "IPv4/IPv6 URL resolves without brackets");
        studio.configure_client(control_url, tls_for("s7_studio"), false);
        expect(studio.request_control_json("{}") == "{\"ok\":true}", "TLS control works independently");
        expect(studio.stats().data_connections == 0, "control-only client opens no data socket");

        bool rejected = false;
        try { consumer_node.set_data_peers({{"ws://127.0.0.1:1", producer_id}}, tls_for("s7_runtime_node_b")); }
        catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected, "plaintext endpoint rejected");
        rejected = false;
        try { consumer_node.set_data_peers({{control_url, producer_id, true}}, tls_for("s7_runtime_node_b")); }
        catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected, "explicit plaintext policy refuses a TLS endpoint");

        consumer_node.set_data_peers({{data_url, producer_id}}, tls_for("s7_runtime_node_b"));
        expect(wait_for([&] { return consumer_node.stats().data_connections == 1; }), "mutually authenticated data connects alongside control");
        auto c = config("8d3e4f5a-6b7c-4890-a123-456789abcdef");
        c.producer_node = producer_id;
        c.consumer_nodes = {consumer_id};
        const auto producer = producer_node.open_producer(c);
        const auto consumer = consumer_node.open_consumer(c);
        transfer(producer_node, producer, {{&consumer_node, consumer}}, 10000);
        consumer_node.set_data_peers({});
        expect(wait_for([&] { return consumer_node.stats().data_connections == 0; }), "data disconnects independently");
        expect(studio.request_control_json("{}") == "{\"ok\":true}", "control remains usable while data is disconnected");
        consumer_node.set_data_peers({{data_url, producer_id}}, tls_for("s7_runtime_node_b"));
        transfer(producer_node, producer, {{&consumer_node, consumer}}, 10000);
        expect(consumer_node.stream_statuses().front().fault == stream::FaultCode::None, "data resumes without a stream fault");

        if (std::string(address) == "127.0.0.1") {
            const int before = control_requests.load();
            bool denied = false;
            try { RawClient wrong(data_port, "/control"); } catch (const std::runtime_error&) { denied = true; }
            expect(denied, "data-only listener rejects control CONNECT");
            expect(control_requests == before, "plaintext listener never invokes the control handler");
        }
        const auto refused_before = producer_node.stats().connections_rejected;
        transport::BeastRuntimeNetEndpoint wrong_data;
        wrong_data.set_data_peers({{control_url, producer_id}}, tls_for("s7_runtime_node_b"));
        expect(wait_for([&] { return producer_node.stats().connections_rejected > refused_before; }), "control listener refuses data connections");
    }
}

// Peer identity comes from the verified certificate, not from the URL.
void test_node_identity()
{
    constexpr const char* kNodeA = "11111111-2222-3333-4444-555555555555";
    constexpr const char* kNodeB = "33333333-4444-5555-6666-777777777777";
    transport::BeastRuntimeNetEndpoint node_a;
    const auto port = node_a.configure_server(0, tls_for("s7_runtime_node"));
    transport::BeastRuntimeNetEndpoint client;
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_studio"));
    const auto certificate = client.server_certificate();
    expect(certificate && transport::node_uuid_of(*certificate) == std::string(kNodeA), "the server presents node A's identity");
    expect(transport::check_node_identity(certificate, kNodeA) == transport::NodeIdentity::Verified, "claimed A: verified");
    expect(transport::check_node_identity(certificate, kNodeB) == transport::NodeIdentity::Mismatch, "claimed B: mismatch");
    expect(transport::check_node_identity(std::nullopt, kNodeA) == transport::NodeIdentity::Unverified, "no certificate: unverified");

    // A data peer whose certificate is another node is refused.
    transport::BeastRuntimeNetEndpoint consumer;
    consumer.set_data_peers({{"wss://127.0.0.1:" + std::to_string(port), kNodeB}}, tls_for("s7_runtime_node_b"));
    std::vector<std::string> errors;
    expect(wait_for([&] {
               for (auto& error : consumer.take_transport_errors()) {
                   errors.push_back(std::move(error));
               }
               return !errors.empty();
           }),
           "the mismatch is reported");
    expect(errors.front().find("identity mismatch") != std::string::npos, "reported as identity mismatch: " + errors.front());
    expect(consumer.stats().data_connections == 0, "no data connection to the wrong node");
    consumer.set_data_peers({{"wss://127.0.0.1:" + std::to_string(port), kNodeA}}, tls_for("s7_runtime_node_b"));
    expect(wait_for([&] { return consumer.stats().data_connections == 1; }), "the right node is accepted");
}

// A client that resumes its TLS session when it reconnects (as JSSE does by default) is
// accepted: without a session id context the server refused the resumed handshake with a
// fatal internal_error alert.
void test_tls_session_resumption()
{
    transport::BeastRuntimeNetEndpoint node;
    const auto port = node.configure_server(0, tls_for("s7_runtime_node"));
    auto tls = tls_for("s7_runtime_node_b");
    auto ctx = transport::detail::quic_client_context(tls);
    SSL_CTX_set_session_cache_mode(ctx.get(), SSL_SESS_CACHE_CLIENT);
    auto connect = [&](SSL_SESSION* prior) {
        TlsClient client(ctx.get(), port, prior);
        auto* ssl = client.session.get();
        expect((SSL_session_reused(ssl) == 1) == bool(prior), "TLS session reuse");
        expect(wait_for([&] { SSL_handle_events(ssl); auto* ticket = SSL_get_session(ssl);
            return ticket && SSL_SESSION_is_resumable(ticket); }), "server issued a verified session ticket");
        auto* ticket = SSL_get1_session(ssl);
        return std::unique_ptr<SSL_SESSION, decltype(&SSL_SESSION_free)>(ticket, SSL_SESSION_free);
    };
    auto first = connect(nullptr);
    auto second = connect(first.get());
}

// A plain WebSocket server listens on loopback unless an address is given.
void test_plain_server_refused()
{
    transport::BeastRuntimeNetEndpoint endpoint;
    for (const auto* bind : {"127.0.0.1", "0.0.0.0"}) {
        bool rejected = false;
        try { endpoint.configure_server(0, {}, bind); } catch (const std::invalid_argument&) { rejected = true; }
        expect(rejected, "plaintext listeners are rejected on every bind address");
    }
}


// Consumers present distinct certified identities. Both receive the whole stream.
void test_consumers_identified_by_certificate()
{
    constexpr const char* kProducer = "11111111-2222-3333-4444-555555555555";
    constexpr const char* kFirst = "33333333-4444-5555-6666-777777777777";
    constexpr const char* kSecond = "22222222-3333-4444-5555-666666666666";
    transport::BeastRuntimeNetEndpoint producer_node;
    producer_node.set_node_uuid(kProducer);
    const auto url = "wss://127.0.0.1:" + std::to_string(producer_node.configure_server(0, tls_for("s7_runtime_node")));
    transport::BeastRuntimeNetEndpoint first;
    transport::BeastRuntimeNetEndpoint second;
    first.set_node_uuid(kFirst);
    second.set_node_uuid(kSecond);
    first.set_data_peers({{url, kProducer}}, tls_for("s7_runtime_node_b"));
    second.set_data_peers({{url, kProducer}}, tls_for("s7_studio"));

    auto c = config("6b1d2e3f-4a5b-4c6d-8e7f-9a0b1c2d3e4f");
    c.producer_node = kProducer;
    c.consumer_nodes = {kFirst, kSecond};
    const auto producer = producer_node.open_producer(c);
    const auto a = first.open_consumer(c);
    const auto b = second.open_consumer(c);
    transfer(producer_node, producer, {{&first, a}, {&second, b}}, 5000);
    expect(producer_node.stream_statuses().front().unauthorized == 0, "nothing refused");
}

// A consumer accepts a stream only from its producer node, and a producer
// serves it only to its consumer nodes.
void test_stream_bound_to_its_nodes()
{
    constexpr const char* kProducer = "11111111-2222-3333-4444-555555555555";
    constexpr const char* kRogue = "33333333-4444-5555-6666-777777777777";
    constexpr const char* kConsumer = "33333333-4444-5555-6666-777777777777";
    constexpr const char* kOutsider = "22222222-3333-4444-5555-666666666666";
    auto c = config("7c2e3f4a-5b6c-4d7e-8f90-a1b2c3d4e5f6");
    c.producer_node = kProducer;
    c.consumer_nodes = {kConsumer};
    c.max_wait = milliseconds(300);

    transport::BeastRuntimeNetEndpoint producer_node;
    producer_node.set_node_uuid(kProducer);
    const auto producer_url = "wss://127.0.0.1:" + std::to_string(producer_node.configure_server(0, tls_for("s7_runtime_node")));
    transport::BeastRuntimeNetEndpoint rogue_node;
    rogue_node.set_node_uuid(kRogue);
    const auto rogue_url = "wss://127.0.0.1:" + std::to_string(rogue_node.configure_server(0, tls_for("s7_runtime_node_b")));

    // The consumer is connected to both; it RESUMEs only on the producer's connection.
    transport::BeastRuntimeNetEndpoint consumer_node;
    consumer_node.set_node_uuid(kConsumer);
    consumer_node.set_data_peers({{producer_url, kProducer}, {rogue_url, kRogue}}, tls_for("s7_runtime_node_b"));
    expect(wait_for([&] { return consumer_node.stats().data_connections == 2; }), "connected to both nodes");
    const auto consumer = consumer_node.open_consumer(c);
    const auto rogue = rogue_node.open_producer(c);
    const auto producer = producer_node.open_producer(c);
    const double rogue_value = -1.0;
    expect(rogue_node.publish(rogue, &rogue_value, 1).fault == stream::FaultCode::None, "the rogue publishes");
    const double value = 42.0;
    expect(producer_node.publish(producer, &value, 1).fault == stream::FaultCode::None, "the producer publishes");
    double received = 0.0;
    const auto result = consumer_node.receive(consumer, &received, 1);
    expect(result.fault == stream::FaultCode::None && received == 42.0, "the value comes from the producer node");
    std::this_thread::sleep_for(milliseconds(50));
    expect(rogue_node.stream_statuses().front().send_log_depth == 1, "the rogue's packet was never requested");

    // A peer that sends packets without being asked is refused and disconnected.
    const auto consumer_port = consumer_node.configure_server(0, tls_for("s7_runtime_node"));
    RawClient push(consumer_port);
    s7::wire::DataPacket packet;
    packet.type = s7::SignalType::F64;
    packet.stream_alias = static_cast<std::uint32_t>(consumer.value); // the consumer's alias is its handle
    packet.sequence = 1;
    const double pushed = 7.0;
    s7::wire::encode_elements(s7::SignalType::F64, &pushed, 1, packet.payload);
    const auto bytes = s7::wire::encode_data_packet(packet);
    push.write(boost::asio::buffer(bytes));
    expect(push.closed(), "pushed data stream is closed");
    expect(wait_for([&] {
               for (const auto& status : consumer_node.stream_statuses()) {
                   if (status.unauthorized == 1) {
                       return true;
                   }
               }
               return false;
           }),
           "the pushed packet is counted as unauthorized");
    const auto consumer_status = consumer_node.stream_statuses().front();
    expect(consumer_status.fault == stream::FaultCode::None, "the stream is not faulted by it");
    expect(consumer_status.recent_faults.size() == 1 && consumer_status.recent_faults.front().code == stream::FaultCode::UnauthorizedProducer,
           "the refusal is a recent fault");

    // A node that is not a consumer is not served.
    transport::BeastRuntimeNetEndpoint outsider;
    outsider.set_node_uuid(kOutsider);
    outsider.set_data_peers({{producer_url, kProducer}}, tls_for("s7_studio"));
    auto outsider_config = c;
    outsider_config.max_wait = milliseconds(300);
    const auto stolen = outsider.open_consumer(outsider_config);
    double nothing = 0.0;
    expect(outsider.receive(stolen, &nothing, 1).fault == stream::FaultCode::Underrun, "an outsider receives nothing");
    const auto producer_status = producer_node.stream_statuses().front();
    expect(producer_status.unauthorized >= 1, "the outsider's RESUME is counted");
    expect(!producer_status.recent_faults.empty() && producer_status.recent_faults.front().code == stream::FaultCode::UnauthorizedConsumer &&
               producer_status.recent_faults.front().detail == std::string("node ") + kOutsider,
           "the refused consumer is a recent fault naming the node");
    bool reported = false;
    for (const auto& error : producer_node.take_transport_errors()) {
        reported |= error.find("not a configured consumer") != std::string::npos;
    }
    expect(reported, "the refused RESUME is reported");
}

// A peer presenting a different certified identity is refused.
void test_certificate_identity_mismatch()
{
    transport::BeastRuntimeNetEndpoint node;
    node.set_node_uuid("11111111-2222-3333-4444-555555555555");
    const auto url = "wss://127.0.0.1:" + std::to_string(node.configure_server(0, tls_for("s7_runtime_node")));
    transport::BeastRuntimeNetEndpoint consumer;
    consumer.set_data_peers({{url, "dddddddd-4444-4444-8444-000000000004"}}, tls_for("s7_runtime_node_b"));
    std::vector<std::string> errors;
    expect(wait_for([&] {
               for (auto& error : consumer.take_transport_errors()) {
                   errors.push_back(std::move(error));
               }
               return !errors.empty();
           }),
           "the mismatch is reported");
    expect(errors.front().find("identity mismatch") != std::string::npos, "reported as identity mismatch: " + errors.front());
    expect(consumer.stats().data_connections == 0, "no data connection to the wrong node");
}


// Latency is measured over real connections; packets that waited in the
// send log for their consumer arrive late.
void test_latency_over_websocket()
{
    transport::BeastRuntimeNetEndpoint producer_node;
    const auto url = "wss://127.0.0.1:" + std::to_string(producer_node.configure_server(0, tls_for("s7_runtime_node")));
    auto c = config("8d3f4a5b-6c7d-4e8f-9a0b-1c2d3e4f5a6b");
    c.max_latency = milliseconds(100);
    const auto producer = producer_node.open_producer(c);
    // Published before any consumer exists: these wait in the send log.
    std::vector<double> early(100, 1.0);
    expect(producer_node.publish(producer, early.data(), early.size()).fault == stream::FaultCode::None, "published");
    std::this_thread::sleep_for(milliseconds(300));
    transport::BeastRuntimeNetEndpoint consumer_node;
    consumer_node.configure_client(url, tls_for("s7_runtime_node_b"));
    const auto consumer = consumer_node.open_consumer(c);
    std::vector<double> got(100);
    expect(consumer_node.receive(consumer, got.data(), got.size()).fault == stream::FaultCode::None, "received the early values");
    // Then values that travel at once.
    std::vector<double> prompt(64, 2.0);
    expect(producer_node.publish(producer, prompt.data(), prompt.size()).fault == stream::FaultCode::None, "published");
    expect(consumer_node.receive(consumer, prompt.data(), prompt.size()).fault == stream::FaultCode::None, "received");

    const auto status = consumer_node.stream_statuses().front();
    expect(status.latency.samples >= 3, "packets measured: " + std::to_string(status.latency.samples));
    expect(status.latency.max_ns >= 300'000'000, "the waiting packets show their wait: " + std::to_string(status.latency.max_ns));
    expect(status.latency.last_ns < 100'000'000, "a prompt packet is fast: " + std::to_string(status.latency.last_ns));
    expect(status.latency.late >= 1 && !status.recent_faults.empty() && status.recent_faults.front().code == stream::FaultCode::Late &&
               status.fault == stream::FaultCode::None,
           "late packets are reported without stopping the stream");
}

void test_control_timeout_isolation()
{
    transport::BeastRuntimeNetEndpoint server, client;
    server.set_control_request_handler([](const auto&, const std::string& request) {
        if (request == "first") std::this_thread::sleep_for(milliseconds(200));
        return request;
    });
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"), false);
    bool timed_out = false;
    try { (void)client.request_control_json("first", milliseconds(20)); }
    catch (const std::runtime_error&) { timed_out = true; }
    expect(timed_out, "slow request times out");
    expect(wait_for([&] {
        try { return client.request_control_json("second") == "second"; }
        catch (const std::runtime_error&) { return false; }
    }), "late first response cannot satisfy the second request after reconnect");
}

void test_control_identity_reconnect()
{
    constexpr const char* expected = "11111111-2222-3333-4444-555555555555";
    auto server = std::make_unique<transport::BeastRuntimeNetEndpoint>();
    server->set_control_request_handler([](const auto&, const auto&) { return std::string("A"); });
    const auto port = server->configure_server(0, tls_for("s7_runtime_node"), "127.0.0.1");
    transport::BeastRuntimeNetEndpoint client;
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_studio"), false, expected);
    expect(client.request_control_json("test") == "A", "intended TLS node accepts requests");
    server.reset();
    std::atomic<int> requests{0};
    transport::BeastRuntimeNetEndpoint replacement;
    replacement.set_control_request_handler([&](const auto&, const auto&) { ++requests; return std::string("B"); });
    replacement.configure_server(port, tls_for("s7_runtime_node_b"), "127.0.0.1");
    expect(wait_for([&] {
        const auto errors = client.take_transport_errors();
        return std::ranges::any_of(errors, [](const auto& error) { return error.find("identity mismatch") != std::string::npos; });
    }), "reconnect checks expected node identity");
    bool rejected = false;
    try { (void)client.request_control_json("test"); } catch (const std::runtime_error&) { rejected = true; }
    expect(rejected && requests == 0, "wrong node receives no control request");
}

void test_control_backlog_limits()
{
    std::atomic<bool> release{false}, started{false};
    std::atomic<int> queued_calls{0};
    transport::BeastRuntimeNetEndpoint server({.max_pending_control_requests = 2, .max_pending_control_bytes = 128});
    // Release a blocked handler even when a check throws before normal cleanup.
    struct Release { std::atomic<bool>& flag; ~Release() { flag = true; } } guard{release};
    server.set_control_request_handler([&](const auto&, const std::string& text) {
        if (text == "blocked") { started = true; while (!release) std::this_thread::sleep_for(milliseconds(1)); }
        if (text == "queued") ++queued_calls;
        return text;
    });
    const auto port = server.configure_server(0, tls_for("s7_runtime_node"));
    RawClient first(port, "/control"); first.write(boost::asio::buffer(std::string("blocked")));
    expect(wait_for([&] { return started.load(); }), "handler is blocked");
    RawClient queued(port, "/control"); queued.write(boost::asio::buffer(std::string("queued")));
    expect(wait_for([&] { return server.stats().messages_received == 2; }), "second peer queued");
    RawClient excess(port, "/control"); excess.write(boost::asio::buffer(std::string("excess")));
    expect(excess.closed(), "global pending request limit closes overload");
    queued.stream.reset();
    first.write(boost::asio::buffer(std::string("pipeline")));
    expect(first.closed(), "one peer cannot pipeline unbounded handler work");
    expect(wait_for([&] { return server.stats().control_connections == 0; }), "disconnected queued peer is noticed");
    release = true;
    transport::BeastRuntimeNetEndpoint healthy;
    healthy.configure_client("wss://127.0.0.1:" + std::to_string(port), tls_for("s7_runtime_node_b"), false);
    expect(wait_for([&] { try { return healthy.request_control_json("healthy") == "healthy"; } catch (...) { return false; } }),
           "control service recovers for another peer after overload");
    expect(queued_calls == 0, "disconnected queued handler is discarded");
    transport::BeastRuntimeNetEndpoint tiny({.max_pending_control_requests = 2, .max_pending_control_bytes = 4});
    std::atomic<int> calls{0};
    tiny.set_control_request_handler([&](const auto&, const auto&) { ++calls; return std::string(5, 'x'); });
    const auto tiny_port = tiny.configure_server(0, tls_for("s7_runtime_node"));
    RawClient too_big(tiny_port, "/control"); too_big.write(boost::asio::buffer(std::string(5, 'x')));
    expect(too_big.closed() && calls == 0, "pending byte budget rejects input before queueing");
    transport::BeastRuntimeNetEndpoint reply_client;
    reply_client.configure_client("wss://127.0.0.1:" + std::to_string(tiny_port), tls_for("s7_runtime_node_b"), false);
    bool reply_rejected = false;
    try { (void)reply_client.request_control_json("ok"); } catch (const std::runtime_error&) { reply_rejected = true; }
    expect(reply_rejected && calls == 1, "response byte budget closes oversized reply");
}

// A graph that steps as fast as it can publishes one element per step (NetSink). Each
// publish asks the I/O thread to send; if every request queued a handler of its own, write
// completions, ACKs and batch flushes would wait behind millions of them and the stream would
// all but stop while the producer runs flat out.
void test_one_element_publishes_keep_flowing()
{
    const auto certs = std::filesystem::path(S7_TEST_CERT_DIR);
    auto tls = [&](const char* name) {
        transport::TlsConfig t;
        t.enabled = true;
        t.cert_file = (certs / (std::string(name) + ".cert.pem")).string();
        t.key_file = (certs / (std::string(name) + ".key.pem")).string();
        t.ca_file = (certs / "s7_root_ca.cert.pem").string();
        return t;
    };
    transport::BeastRuntimeNetEndpoint server;
    transport::BeastRuntimeNetEndpoint client;
    const auto port = server.configure_server(0, tls("s7_runtime_node"));
    client.configure_client("wss://127.0.0.1:" + std::to_string(port), tls("s7_runtime_node_b"));
    auto fast = config("4e3f7c0a-1b5d-4e9f-8d6f-8c4a5f6e7d8b");
    fast.max_elements_per_packet = 1024;
    fast.send_log_max_packets = 4096;
    const auto producer = server.open_producer(fast);
    const auto consumer = client.open_consumer(fast);
    constexpr std::size_t kCount = 2'000'000;
    constexpr std::size_t kChunk = 1024;
    std::string failure;        // written by the reader thread only
    std::string publish_failure; // written by this thread only
    std::atomic<bool> reader_done{false}; // the reader stopped early: stop publishing
    const auto start = std::chrono::steady_clock::now();
    double longest_gap_ms = 0; // the longest wait for the next 1024 values
    std::thread reader([&] {
        std::vector<double> chunk(kChunk);
        auto last = std::chrono::steady_clock::now();
        for (std::size_t base = 0; base < kCount; base += kChunk) {
            const auto want = std::min(kChunk, kCount - base);
            const auto result = client.receive(consumer, chunk.data(), want);
            const auto now = std::chrono::steady_clock::now();
            longest_gap_ms = std::max(longest_gap_ms, std::chrono::duration<double, std::milli>(now - last).count());
            last = now;
            if (result.fault != stream::FaultCode::None || result.received != want) {
                failure = "consumer faulted at " + std::to_string(base) + ": " + stream::to_string(result.fault);
                reader_done.store(true);
                return;
            }
            for (std::size_t i = 0; i < want; ++i) {
                if (chunk[i] != static_cast<double>(base + i)) {
                    failure = "consumer got " + std::to_string(chunk[i]) + " at " + std::to_string(base + i);
                    reader_done.store(true);
                    return;
                }
            }
        }
    });
    for (std::size_t i = 0; i < kCount && !reader_done.load(); ++i) {
        const double value = static_cast<double>(i);
        const auto result = server.publish(producer, &value, 1);
        if (result.fault != stream::FaultCode::None) {
            publish_failure = "publish faulted at " + std::to_string(i) + ": " + stream::to_string(result.fault);
            break;
        }
    }
    reader.join();
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    expect(failure.empty(), failure);
    expect(publish_failure.empty(), publish_failure);
    std::cout << "one-element publishes: " << kCount << " values in " << seconds << " s, longest gap " << longest_gap_ms << " ms\n";
    // Measured on a laptop: about 5 ms with one pump queued at a time, 2.5 to 2.8 s (the whole
    // publishing time) with a pump per publish.
    expect(longest_gap_ms < 500.0, "values keep arriving while the producer publishes flat out: longest gap " +
                                       std::to_string(longest_gap_ms) + " ms");
}

} // namespace

int main()
try {
    test_control_timeout_isolation();
    test_control_identity_reconnect();
    test_control_backlog_limits();
    test_one_element_publishes_keep_flowing();
    test_both_directions();
    test_stream_packet_limit_over_websocket();
    test_small_packets_are_not_delayed();
    test_stalled_ack_queue();
    test_frame_credit_after_reconnect();
    test_resume_across_dropped_connections();
    test_recovered_consumer_resumes();
    test_two_mtls_consumers();
    test_malformed_message_closes_connection();
    test_inbound_limit();
    test_silent_peer_handshake_times_out();
    test_pending_handshakes_count_against_limit();
    test_reopen_continues_stream();
    test_reopen_drops_removed_consumer();
    test_mutual_streams_over_two_connections();
    test_data_peer_retried();
    test_node_identity();
    test_tls_session_resumption();
    test_separate_listeners();
    test_plain_server_refused();
    test_consumers_identified_by_certificate();
    test_stream_bound_to_its_nodes();
    test_certificate_identity_mismatch();
    test_latency_over_websocket();
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "s7transport beast stream smoke: " << ex.what() << '\n';
    return 1;
}
