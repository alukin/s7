// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "../src/http2_session.hpp"
#include <stdexcept>
#include <string_view>

using s7::transport::detail::Http2Session;

static void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

static bool transfer(Http2Session& from, Http2Session& to)
{
    bool progress = false;
    for (;;) {
        auto bytes = from.output();
        if (bytes.empty()) return progress;
        // Session parsing must also tolerate a frame split by TCP.
        to.receive(std::span(bytes).first(1));
        to.receive(std::span(bytes).subspan(1));
        progress = true;
    }
}

int main()
{
    using Event = Http2Session::Event;
    Http2Session client(true), server(false, 2);
    require(!client.can_connect(), "CONNECT requires the peer's setting");
    transfer(client, server);
    transfer(server, client);
    require(client.can_connect(), "server advertises extended CONNECT");
    const auto control = client.connect("localhost", "/control", true, {});
    const auto data = client.connect("localhost", "/data", true, {});
    transfer(client, server);
    unsigned requests{};
    for (const auto& event : server.events()) {
        if (event.kind != Event::HeadersReceived) continue;
        require(event.headers.at(":method") == "CONNECT" && event.headers.at(":protocol") == "websocket" &&
                event.headers.at("sec-websocket-version") == "13", "RFC 8441 request");
        require(event.headers.at(":path") == (event.stream == control ? "/control" : "/data"), "stream routing");
        server.respond(event.stream, 200, {});
        ++requests;
    }
    require(requests == 2 && data != control, "independent HTTP/2 streams");
    transfer(server, client);
    unsigned responses{};
    for (const auto& event : client.events()) {
        if (event.kind == Event::HeadersReceived && event.headers.at(":status") == "200") ++responses;
    }
    require(responses == 2, "both CONNECT streams admitted");
    Http2Session::Bytes payload(256 * 1024);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i);
    client.write(data, payload);
    client.write(control, {1,2,3});
    Http2Session::Bytes received;
    bool got_control = false;
    for (;;) {
        const bool wrote = transfer(client, server);
        for (auto& event : server.events()) {
            if (event.kind != Event::Data) continue;
            if (event.stream == control) got_control = event.data == Http2Session::Bytes{1,2,3};
            else received.insert(received.end(), event.data.begin(), event.data.end());
        }
        if (!transfer(server, client) && !wrote) break;
    }
    require(client.drained(data) && received == payload && got_control, "flow-controlled DATA");
    client.reset(data);
    transfer(client, server);
    server.write(control, {4}, true);
    transfer(server, client);
    bool survived = false;
    bool ended = false;
    for (auto& event : client.events()) {
        if (event.kind == Event::End && event.stream == control) ended = true;
        if (event.kind == Event::Data && event.stream == control && event.data == Http2Session::Bytes{4}) survived = true;
    }
    require(ended, "final DATA carries END_STREAM");
    require(survived, "resetting one stream preserves the other");
}
