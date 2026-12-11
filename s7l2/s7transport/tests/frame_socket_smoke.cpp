// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
// Frame services over actual WebSocket / mutual-TLS sockets. RuntimeService's
// deployment and capability path is deliberately not part of this fixture.
#include <s7/frame_transport.hpp>
#include <s7/quic.h>
#include "../src/websocket_frames.hpp"
#include <chrono>
#include <iostream>
#include <thread>

namespace f = s7::frames;
namespace w = s7::wire;
namespace detail = s7::transport::detail;
namespace {
void check(bool value, const char* error) { if (!value) throw std::runtime_error(error); }

template<typename Predicate> void until(Predicate ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (!ready()) {
        check(std::chrono::steady_clock::now() < deadline, "QUIC exchange timed out");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void run(f::Encoding encoding) {
    f::Descriptor d; d.channels = {"L", "R"}; d.max_frames_per_packet = 128;
    d.window_packets = 2; d.window_frames = 256; d.encoding = encoding;
    auto send = std::make_shared<f::BufferPool>(2, f::kMaxMessageBytes);
    auto receive = std::make_shared<f::BufferPool>(2, w::kMaxPayloadBytes);
    s7::stream::MemorySequenceStore sequences;
    f::FrameSink sink(d, sequences, send); f::FrameSource source(d, receive); sink.resume("peer", 0);
    const std::string dir = S7_TEST_CERT_DIR;
    const auto ca = dir + "/s7_root_ca.cert.pem";
    const auto cert = dir + "/s7_runtime_node.cert.pem";
    const auto key = dir + "/s7_runtime_node.key.pem";
    std::unique_ptr<void, decltype(&s7q_stop)> listener(
        s7q_listen("127.0.0.1", 0, ca.c_str(), cert.c_str(), key.c_str(), 0, 1, 1), s7q_stop);
    check(bool(listener), "cannot listen");
    using Stream = std::unique_ptr<void, decltype(&s7q_close)>;
    Stream client(s7q_dial("127.0.0.1", s7q_port(listener.get()), "/data", ca.c_str(), cert.c_str(), key.c_str()), s7q_close);
    Stream server(nullptr, s7q_close);
    check(bool(client), "cannot dial");
    until([&] {
        const auto client_state = s7q_step(client.get());
        if (!server) server.reset(s7q_accept(listener.get()));
        const auto server_state = server ? s7q_step(server.get()) : 0;
        check(client_state >= 0 && server_state >= 0, "QUIC handshake failed");
        return client_state == 1 && server_state == 1;
    });

    auto transfer = [&](bool from_client, std::span<const uint8_t> payload) {
        auto sender = from_client ? client.get() : server.get();
        auto receiver = from_client ? server.get() : client.get();
        auto frame = detail::ws_frame(from_client, 2, payload);
        check(s7q_write(sender, frame.data(), frame.size()) == 1, "QUIC write failed");
        detail::FrameDecoder decoder(!from_client, f::kMaxMessageBytes);
        std::optional<detail::WsMessage> message;
        until([&] {
            check(s7q_step(sender) == 1 && s7q_step(receiver) == 1, "QUIC link closed");
            const uint8_t* bytes{};
            auto count = s7q_read(receiver, &bytes);
            if (count) decoder.append({bytes, count});
            message = decoder.next();
            return message.has_value();
        });
        check(message->opcode == 2, "expected binary frame");
        return std::move(message->payload);
    };
    for (unsigned block = 0; block < 13; ++block) {
        std::vector<float> input(256);
        if (block < 12) {
            for (unsigned i = 0; i < input.size(); ++i) input[i] = float(block * 256 + i) / 4096;
            check(sink.publish_copy(input.data(), 128).frames == 128, "publish failed");
        } else sink.fault(f::Status::SourceOverflow, 7);
        auto message = sink.next_message("peer");
        check(bool(message) && source.on_message(transfer(true, message.bytes())), "frame rejected");
        check(source.consumed_up_to() == block, "receipt advanced ACK");
        if (block < 12) {
            std::vector<float> output(256);
            check(source.receive_copy(output.data(), 47).frames == 47, "partial read failed");
            check(source.receive_copy(output.data() + 94, 81).frames == 81 && output == input, "sample mismatch");
        } else check(source.consume(0).status == f::Status::SourceOverflow, "loss marker missing");
        auto ack = w::decode_control_message(transfer(false, w::encode_control_message({w::ControlKind::Ack, 1, source.consumed_up_to(), {}})));
        check(ack.kind == w::ControlKind::Ack && ack.next_expected == block + 1, "invalid ACK");
        sink.acknowledge("peer", ack.next_expected);
        check(sink.log_depth() == 0, "consumption did not release log");
    }
    check(sink.state() == f::SourceState::Faulted, "terminal not consumed");
}
}
int main() {
    try {
        for (auto encoding : {f::Encoding::Raw, f::Encoding::Lz4, f::Encoding::Zstd}) if (f::encoding_available(encoding)) {
            run(encoding);
        }
        std::cout << "frame WebSocket/TLS transfer, consumption ACK and fault checks passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
