// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

// The Headless Nodes panel's trust display: a node is trusted only when the
// certificate it presents carries the node_uuid it claims; another node's
// report that it is trusted is only a claim.
#include <QApplication>
#include <QEventLoop>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>

#include <boost/json.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <thread>

#include "headless_nodes_panel.hpp"
#include "studio_control_client.hpp"

namespace {

namespace json = boost::json;
namespace transport = s7::transport;

constexpr const char* kNodeA = "11111111-2222-3333-4444-555555555555"; // the identity in s7_runtime_node's certificate
constexpr const char* kNodeB = "33333333-4444-5555-6666-777777777777";
constexpr const char* kAbsent = "cccccccc-0000-4000-8000-00000000000c";


std::string cert(const char* name)
{
    return (std::filesystem::path(S7_TEST_CERT_DIR) / name).string();
}

// A control endpoint answering HELLO, GET_NODE_INFO and GET_PEERS as the node it claims to be.
struct FakeNode {
    transport::BeastRuntimeNetEndpoint endpoint;
    std::string url;

    FakeNode(const std::string& claimed_uuid, const std::string& name, json::array peers = {})
    {
        const transport::TlsConfig server_tls {.enabled = true,
                          .cert_file = cert("s7_runtime_node.cert.pem"),
                          .key_file = cert("s7_runtime_node.key.pem"),
                          .ca_file = cert("s7_root_ca.cert.pem"),
                          .require_client_cert = true};
        const auto port = endpoint.configure_server(0, server_tls);
        url = "wss://127.0.0.1:" + std::to_string(port);
        endpoint.set_control_request_handler([claimed_uuid, name, peers, url = url](const transport::ControlPeer&, const std::string& text) {
            const auto request = json::parse(text).as_object();
            const auto type = std::string(request.at("type").as_string());
            json::object response{{"request_id", request.at("request_id")}, {"protocol_version", 1}};
            if (type == "HELLO") {
                response["type"] = "HELLO_OK";
                response["node_uuid"] = claimed_uuid;
                response["node_name"] = name;
            } else if (type == "GET_NODE_INFO") {
                response["type"] = "NODE_INFO";
                response["node"] = json::object{{"node_uuid", claimed_uuid}, {"node_name", name}};
                response["network"] = json::object{{"listen_url", url}, {"data_listen_url", "wss://127.0.0.1:9200"},
                                                    {"data_security", "mtls"}, {"separate_data_listener", true}};
            } else {
                response["type"] = "PEERS";
                response["peers"] = peers;
            }
            return json::serialize(response);
        });
    }
};

int fail(const std::string& what)
{
    std::fprintf(stderr, "nodes panel test: %s\n", what.c_str());
    return 1;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--probe-tls") {
        const transport::TlsConfig tls{.enabled = true,
                                       .cert_file = cert("s7_studio.cert.pem"),
                                       .key_file = cert("s7_studio.key.pem"),
                                       .ca_file = cert("s7_root_ca.cert.pem")};
        try {
            (void)s7studio::ui::requestStudioControl(argv[2], "{}", tls, std::atomic_bool{false}, std::chrono::seconds(5));
        } catch (const std::exception& error) {
            return fail(error.what());
        }
        return 0;
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    // A: presents node A's certificate and claims A; it reports an absent node as trusted.
    FakeNode honest(kNodeA, "a",
                    json::array{json::object{{"endpoint", "wss://127.0.0.1:1"}, {"node_uuid", kAbsent}, {"node_name", "absent"},
                                             {"trust_state", "verified"}, {"reachability", "online"}}});
    // B: presents node A's certificate but claims to be node B.
    FakeNode impostor(kNodeB, "b");


    s7studio::ui::HeadlessNodesPanel panel;
    panel.setClientCertificate(QString::fromStdString(cert("s7_root_ca.cert.pem")), QString::fromStdString(cert("s7_studio.cert.pem")),
                               QString::fromStdString(cert("s7_studio.key.pem")));
    for (const auto* node : {&honest, &impostor}) {
        panel.addSeed(QString::fromStdString(node->url));
    }
    QEventLoop loop;
    QObject::connect(&panel, &s7studio::ui::HeadlessNodesPanel::refreshed, &loop, &QEventLoop::quit);
    bool timed_out = false;
    QTimer::singleShot(30000, &loop, [&] {
        timed_out = true;
        loop.quit();
    });
    panel.refreshNow();
    loop.exec();
    if (timed_out) {
        return fail("the refresh did not finish");
    }

    std::map<std::string, std::string> trust;
    for (const auto& node : panel.knownNodes()) {
        if (node.verified != (node.trustState == QStringLiteral("verified")))
            return fail("the known-node verification flag disagrees with the direct trust check");
        if (node.trustState == QStringLiteral("verified")) {
            if (node.dataEndpoint != QStringLiteral("wss://127.0.0.1:9200") || node.dataSecurity != QStringLiteral("mtls")) {
                return fail("verified node's separate data endpoint was not retained");
            }
        } else if (!node.dataEndpoint.isEmpty() || !node.dataSecurity.isEmpty()) {
            return fail("unverified node supplied data endpoint configuration");
        }
        trust[node.nodeUuid.toStdString()] = node.trustState.toStdString();
        std::printf("%s %s %s\n", node.nodeUuid.toStdString().c_str(), node.endpoint.toStdString().c_str(),
                    node.trustState.toStdString().c_str());
    }
    const std::map<std::string, std::string> expected{
        {kNodeA, "verified"},          // its certificate carries the node_uuid it claims
        {kNodeB, "identity_mismatch"}, // its certificate is node A's
        {kAbsent, "unverified"},       // only reported as trusted by A
    };
    for (const auto& [uuid, state] : expected) {
        if (trust[uuid] != state) {
            return fail("node " + uuid + " is " + (trust.contains(uuid) ? trust[uuid] : std::string("missing")) + ", expected " + state);
        }
    }
    // Refresh with an empty seed list says what is missing (#32).
    {
        s7studio::ui::HeadlessNodesPanel empty;
        bool refreshed = false;
        QObject::connect(&empty, &s7studio::ui::HeadlessNodesPanel::refreshed, [&] { refreshed = true; });
        empty.findChild<QPushButton*>(QStringLiteral("refreshButton"))->click();
        const auto overview = empty.findChild<QPlainTextEdit*>(QStringLiteral("networkOverview"))->toPlainText();
        if (!refreshed || !overview.startsWith(QStringLiteral("No seeds: add a node address first")))
            return fail("refresh with no seeds did not say so: " + overview.toStdString());
    }
    // Refresh takes an address typed but not yet added (#32).
    {
        s7studio::ui::HeadlessNodesPanel typed;
        typed.setClientCertificate(QString::fromStdString(cert("s7_root_ca.cert.pem")), QString::fromStdString(cert("s7_studio.cert.pem")), QString::fromStdString(cert("s7_studio.key.pem")));
        auto* input = typed.findChild<QLineEdit*>(QStringLiteral("seedInput"));
        auto* seeds = typed.findChild<QListWidget*>(QStringLiteral("seedList"));
        input->setText(QStringLiteral("  ") + QString::fromStdString(honest.url) + QStringLiteral(" "));
        QEventLoop typedLoop;
        QObject::connect(&typed, &s7studio::ui::HeadlessNodesPanel::refreshed, &typedLoop, &QEventLoop::quit);
        QTimer::singleShot(30000, &typedLoop, [&] {
            timed_out = true;
            typedLoop.quit();
        });
        typed.findChild<QPushButton*>(QStringLiteral("refreshButton"))->click();
        if (seeds->count() != 1 || seeds->item(0)->text() != QString::fromStdString(honest.url) || !input->text().isEmpty())
            return fail("refresh did not add the typed seed");
        typedLoop.exec();
        if (timed_out) return fail("the typed-seed refresh did not finish");
        bool found = false;
        for (const auto& node : typed.knownNodes()) found = found || node.nodeUuid.toStdString() == kNodeA;
        if (!found) return fail("the typed seed was not discovered");
        // Pressing Refresh again does not list the same address twice.
        input->setText(QString::fromStdString(honest.url));
        typed.findChild<QPushButton*>(QStringLiteral("refreshButton"))->click();
        typedLoop.exec();
        if (timed_out || seeds->count() != 1) return fail("refresh listed a typed seed twice");
    }
    // Closing the panel during discovery must retire its worker before any
    // result can touch widgets that are being destroyed.
    {
        auto closing = std::make_unique<s7studio::ui::HeadlessNodesPanel>();
        closing->addSeed(QString::fromStdString(honest.url));
        closing->refreshNow();
        closing.reset();
    }
    // A silent peer must not keep the panel's worker alive until the network
    // timeout when the panel is closed during its WebSocket handshake.
    {
        using Udp = boost::asio::ip::udp;
        boost::asio::io_context io;
        Udp::socket listener(io, {boost::asio::ip::address_v4::loopback(), 0});
        std::array<char, 16384> datagram{};
        std::promise<bool> accepted;
        auto acceptedFuture = accepted.get_future();
        listener.async_receive(boost::asio::buffer(datagram), [&](const boost::system::error_code& error, std::size_t size) { accepted.set_value(!error && size > 0); });
        std::thread acceptThread([&] { io.run(); });

        auto closing = std::make_unique<s7studio::ui::HeadlessNodesPanel>();
        closing->setClientCertificate(QString::fromStdString(cert("s7_root_ca.cert.pem")), {}, {});
        closing->addSeed(QStringLiteral("wss://127.0.0.1:%1").arg(listener.local_endpoint().port()));
        closing->refreshNow();
        const bool connected = acceptedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready && acceptedFuture.get();
        if (!connected) listener.cancel();
        acceptThread.join();
        const auto beforeClose = std::chrono::steady_clock::now();
        closing.reset();
        if (!connected || std::chrono::steady_clock::now() - beforeClose > std::chrono::seconds(1))
            return fail("closing during a silent peer handshake did not cancel discovery promptly");

        // The same silent listener also bounds a request when the panel stays open.
        std::atomic_bool cancelled = false;
        s7studio::ui::DiscoveryConfig config;
        config.caFile = QString::fromStdString(cert("s7_root_ca.cert.pem"));
        config.seeds.push_back(QStringLiteral("wss://127.0.0.1:%1").arg(listener.local_endpoint().port()));
        const auto beforeTimeout = std::chrono::steady_clock::now();
        const auto found = s7studio::ui::NodeDiscovery::discover(config, cancelled);
        const auto elapsed = std::chrono::steady_clock::now() - beforeTimeout;
        if (elapsed > std::chrono::seconds(5) || found.size() != 1 ||
            !found.first().detailText.contains(QStringLiteral("timed out")))
            return fail("silent peer discovery did not report a bounded timeout");
    }
    std::printf("nodes panel trust: OK\n");
    return 0;
}
