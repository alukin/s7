// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <array>
#include <barrier>
#include <future>
#include <cassert>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <iostream>
#include <memory>
#include <map>
#include <optional>
#include <random>
#include <semaphore>
#include <stdexcept>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <boost/json.hpp>

#include <s7/base64url.hpp>
#include <s7/builtin_element_registry.hpp>
#include <s7/canonical_json.hpp>
#include <s7/deployment_client.hpp>
#include <s7/net.hpp>
#include <s7/control_plane.hpp>
#include <s7/element_registry.hpp>
#include <s7/runtime_service.hpp>
#include <s7/resampler.hpp>
#include <s7/transport.hpp>

#ifndef S7_TEST_CERT_DIR
#define S7_TEST_CERT_DIR "s7runtime/examples/certs"
#endif

namespace {

namespace json = boost::json;
using s7::transport::ControlPeer;

// Development placeholder for the control-node role (see tools/generate_test_runtime_certs.sh).
constexpr const char* kStudioKeyPurposeOid = "2.25.4266950079767543379770189370854073200";

std::string cert_path(const std::string& name)
{
    return (std::filesystem::path(S7_TEST_CERT_DIR) / name).string();
}

std::filesystem::path make_temp_state_dir(const std::string& label)
{
    std::random_device random;
    auto dir = std::filesystem::temp_directory_path() / ("s7runtime-test-" + label + "-" + std::to_string(random()));
    std::filesystem::create_directories(dir);
    return dir;
}

ControlPeer verified_peer(const std::string& certificate_name)
{
    return ControlPeer{.tls = true, .certificate = s7::transport::inspect_certificate_file(cert_path(certificate_name))};
}

// A clock taken as synchronized, so tests do not depend on the host's NTP state.
s7::clock::SyncStatus assumed_clock()
{
    return {.synchronized = true, .max_error_ns = 0, .estimated_error_ns = 0, .source = "assumed"};
}

s7::ControlAuthorization studio_authorization()
{
    return s7::ControlAuthorization{
        .studio_key_purpose_oid = kStudioKeyPurposeOid,
        .studio_certificate_sha256 = s7::transport::inspect_certificate_file(cert_path("s7_studio.cert.pem")).fingerprint_sha256,
    };
}

json::object constant_gain_fragment(const double value)
{
    auto fragment = json::parse(R"json({
        "name": "fragment",
        "dt": 1.0,
        "elements": [
            { "id": "source", "type": "Constant", "params": { "value": 0.0 } },
            { "id": "gain", "type": "Gain", "params": { "factor": 1.0 } }
        ],
        "connections": [ { "from_element": "source", "from_port": 0, "to_element": "gain", "to_port": 0 } ]
    })json").as_object();
    fragment["elements"].as_array()[0].as_object()["params"].as_object()["value"] = value;
    return fragment;
}

// The node the test control planes run as (also the SAN of s7_runtime_node.cert.pem).
constexpr const char* kNodeUuid = "11111111-2222-3333-4444-555555555555";

// A diagram with every element of the fragment placed on `node_uuid`.
json::object diagram_on_node(const json::object& fragment, const std::string& node_uuid = kNodeUuid)
{
    auto schema = fragment;
    if (auto* elements = schema.if_contains("elements"); elements && elements->is_array()) {
        for (auto& element : elements->as_array()) {
            element.as_object()["node"] = node_uuid;
        }
    }
    return json::object{
        {"document_kind", "s7.diagram"},
        {"runtime_nodes", json::array{json::object{{"node_uuid", node_uuid}, {"name", "test"}, {"endpoint", ""}}}},
        {"schema", std::move(schema)},
        {"dt", 1.0},
    };
}

json::object prepare_request(const std::string& deployment_id,
                             const std::uint64_t revision,
                             const std::uint64_t base_revision,
                             const json::object& fragment,
                             const std::optional<json::object>& required_caps = std::nullopt,
                             const std::string& node_uuid = kNodeUuid)
{
    json::object configuration{
        {"project_revision", "git:" + deployment_id + "-" + std::to_string(revision)},
        {"diagram", diagram_on_node(fragment, node_uuid)},
    };
    configuration["configuration_digest"] = s7::configuration_digest(configuration);

    json::object deployment{
        {"deployment_id", deployment_id},
        {"revision", revision},
        {"base_revision", base_revision},
        {"configuration", std::move(configuration)},
    };
    if (required_caps) {
        deployment["requires"] = *required_caps;
    }
    return json::object{
        {"type", "PREPARE_DEPLOYMENT"},
        {"request_id", "prep-" + deployment_id},
        {"protocol_version", 1},
        {"deployment", std::move(deployment)},
    };
}

json::object token_request(const std::string& type,
                           const std::string& deployment_id,
                           const std::uint64_t revision,
                           const std::string& token)
{
    return json::object{
        {"type", type},
        {"request_id", type + "-" + deployment_id},
        {"protocol_version", 1},
        {"deployment_id", deployment_id},
        {"revision", revision},
        {"prepare_token", token},
    };
}

void expect(const bool condition, const std::string& what)
{
    if (!condition) {
        throw std::runtime_error("Check failed: " + what);
    }
}

void expect_error(const json::object& response, const std::string& code, const std::string& what)
{
    const auto* type = response.if_contains("type");
    const auto* actual = response.if_contains("code");
    expect(type && type->as_string() == "ERROR" && actual && actual->as_string() == code,
           what + ": expected " + code + ", got " + json::serialize(response));
}

// Stands in for the runtime: records which configuration is active.
class FakeHost final : public s7::DeploymentHost {
public:
    struct Staged final : s7::StagedConfiguration {
        double value{};
    };

    auto stage(const s7::NodePart& part) -> std::unique_ptr<s7::StagedConfiguration> override
    {
        if (stage_gate) stage_gate->arrive_and_wait();
        const auto& fragment = part.schema;
        if (fragment.at("elements").as_array()[0].as_object().at("params").as_object().contains("broken")) {
            throw std::invalid_argument("fragment is broken");
        }
        auto staged = std::make_unique<Staged>();
        staged->value = fragment.at("elements").as_array()[0].as_object().at("params").as_object().at("value").to_number<double>();
        return staged;
    }

    void activate(s7::StagedConfiguration& staged, s7::DeploymentActivation) override
    {
        if (on_activate) on_activate();
        if (fail_next_activation) {
            fail_next_activation = false;
            throw std::runtime_error("device unavailable");
        }
        active_value = dynamic_cast<Staged&>(staged).value;
    }

    auto execution_state() const -> std::string override { return "stepping"; }

    std::optional<double> active_value;
    bool fail_next_activation{false};
    std::barrier<>* stage_gate{};
    std::function<void()> on_activate;
};

class Client {
public:
    Client(s7::ControlPlane& control, ControlPeer peer) : control_(control), peer_(std::move(peer)) {}

    json::object send(const json::object& request)
    {
        return s7::parse_json_precise(control_.handle_request_json(peer_, json::serialize(request))).as_object();
    }

private:
    s7::ControlPlane& control_;
    ControlPeer peer_;
};

void test_concurrent_prepare()
{
    std::barrier both_staged(2);
    auto host = std::make_shared<FakeHost>();
    host->stage_gate = &both_staged;
    s7::ControlPlane control({.node_uuid = kNodeUuid}, {.authorization = studio_authorization(), .deployment_host = host});
    Client studio(control, verified_peer("s7_studio.cert.pem"));
    auto prepare = [&](double value) {
        auto request = prepare_request("concurrent", 1, 0, constant_gain_fragment(value));
        request["request_id"] = std::to_string(value);
        return studio.send(request);
    };
    auto first = std::async(std::launch::async, prepare, 1.);
    auto second = prepare(2.);
    auto other = first.get();
    if (other.contains("code")) std::swap(second, other); // Either staging call can win.
    expect(other.at("prepare_status") == "READY", "one prepare wins");
    expect_error(second, "INVALID_REQUEST", "concurrent conflicting prepare cannot borrow a token");

    using namespace std::chrono_literals;
    std::binary_semaphore activating{0}, finish{0};
    host->on_activate = [&] { activating.release(); finish.try_acquire_for(5s); };
    auto commit = std::async(std::launch::async, [&] {
        return studio.send(token_request("COMMIT_DEPLOYMENT", "concurrent", 1, other.at("prepare_token").as_string().c_str()));
    });
    expect(activating.try_acquire_for(3s), "commit reached activation");
    auto status = std::async(std::launch::async, [&] {
        return studio.send(json::object{{"type","LIST_DEPLOYMENTS"},{"protocol_version",1},{"request_id","status"}});
    });
    const bool responsive = status.wait_for(2s) == std::future_status::ready;
    finish.release();
    expect(responsive && status.get().at("active_revision") == 0, "status reads the previous revision during activation");
    expect(commit.get().at("committed").as_bool(), "winning deployment committed");
}

void test_shutdown_drains_control()
{
    using namespace std::chrono_literals;
    const auto dir = make_temp_state_dir("drain");
    {
        std::promise<void> entered, release;
        auto gate = release.get_future().share();
        auto cfg = s7::JsonSchemaLoader::load_from_json(json::parse(
            R"({"name":"drain","dt":0.001,"elements":[],"websocket":{"server":{"enabled":true,"port":0}}})"));
        auto node = std::make_unique<s7::RuntimeService>(cfg, dir);
        auto endpoint = node->network_endpoint();
        const auto port = node->start_websocket_server();
        node->set_clock_source([&] {
            entered.set_value();
            gate.wait_for(10s);
            return assumed_clock();
        });
        s7::transport::BeastRuntimeNetEndpoint client;
        client.configure_client("ws://127.0.0.1:" + std::to_string(port), {}, false);
        auto call = [&] {
            return client.request_control_json(R"({"type":"GET_NODE_INFO","protocol_version":1,"request_id":"drain"})");
        };
        auto request = std::async(std::launch::async, call);
        expect(entered.get_future().wait_for(5s) == std::future_status::ready, "clock callback reached");
        auto destruction = std::async(std::launch::async, [&] { node.reset(); });
        const bool waited = destruction.wait_for(100ms) == std::future_status::timeout;
        release.set_value();
        destruction.get();
        expect(waited && json::parse(request.get()).at("type") == "NODE_INFO", "shutdown drains admitted requests");
        expect(json::parse(call()).at("type") == "ERROR", "retained endpoint cannot access destroyed node");
    }
    std::filesystem::remove_all(dir);
}

void test_run_boundaries()
{
    using namespace std::chrono_literals;
    const auto dir = make_temp_state_dir("run-boundary");
    {
        auto cfg = s7::JsonSchemaLoader::load_from_json(json::parse(
            R"({"name":"boundary","dt":0.001,"elements":[{"id":"source","type":"Constant","params":{"value":1}}]})"));
        s7::RuntimeService node(cfg, dir);
        for (bool observe : {false, true}) {
            node.initialize_graph();
            s7::NodeRunOptions options;
            if (observe) options.committed = [](const auto&, auto) {};
            std::jthread run([&](std::stop_token stop) { node.run(options, stop); });
            const auto deadline = std::chrono::steady_clock::now() + 3s;
            while (node.step_count() < 1024 && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            expect(node.step_count() >= 1024, "run started");
            auto replace = std::async(std::launch::async, [&] {
                const auto sample = node.active_real_output("source");
                node.initialize_graph();
                return sample;
            });
            const bool replaced = replace.wait_for(3s) == std::future_status::ready;
            run.request_stop();
            run.join();
            expect(replaced && replace.get() == 1 && node.step_count() == 0, "callback-free boundary allows replacement");
        }
        const auto recording = dir / "result.bin";
        auto schema = json::parse(R"({"name":"output","dt":0.001,"elements":[
            {"id":"source","type":"Constant","params":{"value":1}},
            {"id":"sink","type":"RecordingSink","params":{"sample_rate_hz":1000,"type":"F64"}}],
            "connections":[{"from_element":"source","from_port":0,"to_element":"sink","to_port":0}]})");
        schema.at("elements").at(1).at("params").as_object()["file_path"] = recording.string();
        s7::RuntimeService writer(s7::JsonSchemaLoader::load_from_json(schema), dir / "writer");
        writer.initialize_graph();
        std::uintmax_t last = 0;
        for (auto count : {1u, 1022u, 2u}) {
            writer.run({.max_steps = count}, {});
            const auto size = std::filesystem::file_size(recording);
            expect(size >= last + count * sizeof(double), "run flushed the buffered recording before graph release");
            last = size;
        }
    }
    std::filesystem::remove_all(dir);
}

void test_canonical_json()
{
    // RFC 8785 number serialization examples.
    const std::vector<std::pair<std::string, std::string>> numbers{
        {"0", "0"}, {"-0.0", "0"}, {"1", "1"}, {"-1", "-1"}, {"4.50", "4.5"}, {"0.002", "0.002"},
        {"1e-7", "1e-7"}, {"1e-6", "0.000001"}, {"1e21", "1e+21"}, {"1e20", "100000000000000000000"},
        {"1e30", "1e+30"}, {"333333333.33333329", "333333333.3333333"}, {"9007199254740992", "9007199254740992"},
        {"-1.5e-10", "-1.5e-10"}, {"123456789012345680000", "123456789012345680000"},
    };
    for (const auto& [input, expected] : numbers) {
        const auto actual = s7::canonical_json(s7::parse_json_precise(input));
        expect(actual == expected, "canonical number " + input + " -> " + actual + ", expected " + expected);
    }

    // Keys sort by UTF-16 code units; strings use minimal escaping.
    const auto sorted = s7::canonical_json(s7::parse_json_precise(
        R"({"\u20ac":1,"\r":2,"\ufb33":3,"1":4,"\ud83d\ude00":5,"\u0080":6,"\u00f6":7,"b":[true,null,"a\"\\\u0001\u007f/"]})"));
    expect(sorted == "{\"\\r\":2,\"1\":4,\"b\":[true,null,\"a\\\"\\\\\\u0001\x7f/\"],\"\xc2\x80\":6,\"\xc3\xb6\":7,"
                     "\"\xe2\x82\xac\":1,\"\xf0\x9f\x98\x80\":5,\"\xef\xac\xb3\":3}",
           "canonical key order and escaping: " + sorted);

    expect(s7::sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256(abc)");

    bool rejected = false;
    try {
        static_cast<void>(s7::canonical_json(json::value(9007199254740993ULL)));
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    expect(rejected, "integers beyond 2^53 are rejected");
}

void test_authorization()
{
    auto host = std::make_shared<FakeHost>();
    std::vector<std::string> log;
    s7::ControlPlane control{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                                s7::ControlPlaneOptions{
                                    .authorization = studio_authorization(),
                                    .deployment_host = host,
                                    .log = [&log](const std::string& line) { log.push_back(line); },
                                }};
    const auto request = prepare_request("dep-auth", 1, 0, constant_gain_fragment(2.0));

    expect_error(Client(control, ControlPeer{}).send(request), "UNAUTHORIZED", "plain connection");
    expect_error(Client(control, ControlPeer{.tls = true}).send(request), "CERTIFICATE_REQUIRED", "TLS without certificate");

    // A runtime-node certificate is not Studio authority, whatever the JSON says.
    auto claiming = request;
    claiming["studio"] = json::object{{"certificate_sha256", studio_authorization().studio_certificate_sha256}, {"role", "control"}};
    const auto node_response = Client(control, verified_peer("s7_runtime_node.cert.pem")).send(claiming);
    expect_error(node_response, "UNAUTHORIZED", "runtime-node certificate");
    expect(node_response.at("details").as_object().contains("peer_certificate_sha256"), "denial names the peer certificate");

    // A certificate with the Studio role but not the pinned one is refused.
    s7::ControlPlane other_pin{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                                  s7::ControlPlaneOptions{
                                      .authorization = {.studio_key_purpose_oid = kStudioKeyPurposeOid,
                                                        .studio_certificate_sha256 = std::string(64, 'a')},
                                      .deployment_host = host,
                                  }};
    expect_error(Client(other_pin, verified_peer("s7_studio.cert.pem")).send(request), "UNAUTHORIZED", "unpinned Studio");

    // A node without configured Studio authorization accepts no changes.
    s7::ControlPlane unconfigured{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid}, s7::ControlPlaneOptions{.deployment_host = host}};
    expect_error(Client(unconfigured, verified_peer("s7_studio.cert.pem")).send(request), "UNAUTHORIZED", "no Studio configured");

    const auto ok = Client(control, verified_peer("s7_studio.cert.pem")).send(request);
    expect(ok.at("prepare_status").as_string() == "READY", "authorized Studio prepares: " + json::serialize(ok));
    expect(!host->active_value, "prepare does not activate");

    const auto studio_fingerprint = studio_authorization().studio_certificate_sha256;
    expect(std::ranges::any_of(log, [&](const std::string& line) {
               return line.starts_with("control.authorized type=PREPARE_DEPLOYMENT") &&
                      line.find(studio_fingerprint) != std::string::npos;
           }),
           "authorized request is logged with the Studio certificate");
    expect(std::ranges::any_of(log, [](const std::string& line) { return line.starts_with("control.denied"); }),
           "denied requests are logged");
}

void test_deployment_lifecycle()
{
    auto host = std::make_shared<FakeHost>();
    s7::ControlPlane control{
        s7::ControlNodeDescriptor{.node_uuid = kNodeUuid, .element_types = {"Constant", "Gain"}},
        s7::ControlPlaneOptions{.authorization = studio_authorization(), .deployment_host = host}};
    Client studio(control, verified_peer("s7_studio.cert.pem"));

    // Request shape and digest are validated.
    auto tampered = prepare_request("dep-1", 1, 0, constant_gain_fragment(2.0));
    tampered["deployment"].as_object()["configuration"].as_object()["project_revision"] = "git:other";
    expect_error(studio.send(tampered), "INVALID_REQUEST", "digest mismatch");

    auto zero_revision = prepare_request("dep-1", 0, 0, constant_gain_fragment(2.0));
    expect_error(studio.send(zero_revision), "INVALID_REQUEST", "revision 0");

    auto huge_revision = prepare_request("dep-1", 1, 0, constant_gain_fragment(2.0));
    huge_revision["deployment"].as_object()["revision"] = 9007199254740993ULL;
    expect_error(studio.send(huge_revision), "INVALID_REQUEST", "revision beyond 2^53");

    auto no_base = prepare_request("dep-1", 1, 0, constant_gain_fragment(2.0));
    no_base["deployment"].as_object().erase("base_revision");
    expect_error(studio.send(no_base), "INVALID_REQUEST", "missing base_revision");

    for (const auto* malformed : {R"({"elements":"Gain"})", R"({"elements":[42]})", R"({"libraries":[{"version":">=1"}]})",
                                  R"({"hardware":["hw:x"]})", R"({"libraries":[{"library_id":"x","version":"~1"}]})"}) {
        expect_error(studio.send(prepare_request("dep-1", 1, 0, constant_gain_fragment(2.0), json::parse(malformed).as_object())),
                     "INVALID_REQUEST", std::string{"malformed requires "} + malformed);
    }

    // Missing capabilities and invalid configurations are NOT_READY.
    const auto missing = studio.send(prepare_request("dep-1", 1, 0, constant_gain_fragment(2.0),
                                                     json::object{{"elements", json::array{"PlutoSource"}}}));
    expect(missing.at("prepare_status").as_string() == "NOT_READY", "missing element is NOT_READY");
    expect(missing.at("incompatibilities").as_array()[0].as_object().at("code").as_string() == "MISSING_ELEMENT", "issue code");

    auto broken = constant_gain_fragment(2.0);
    broken["elements"].as_array()[0].as_object()["params"].as_object()["broken"] = true;
    const auto invalid = studio.send(prepare_request("dep-broken", 1, 0, broken));
    expect(invalid.at("prepare_status").as_string() == "NOT_READY", "stage failure is NOT_READY");
    expect(invalid.at("incompatibilities").as_array()[0].as_object().at("code").as_string() == "INVALID_CONFIGURATION",
           "stage failure issue code");

    // Prepare is idempotent and the token stays out of listings.
    const auto request = prepare_request("dep-1", 1, 0, constant_gain_fragment(2.0),
                                         json::object{{"elements", json::array{"Constant", "Gain"}}});
    const auto prepared = studio.send(request);
    expect(prepared.at("prepare_status").as_string() == "READY", "prepare READY");
    const std::string token = prepared.at("prepare_token").as_string().c_str();
    expect(token.size() == 5 + 64 && token.starts_with("ptok_"), "256-bit token");
    expect(studio.send(request).at("prepare_token").as_string() == token, "repeated prepare returns the same token");

    const auto listing = studio.send(json::object{{"type", "LIST_DEPLOYMENTS"}, {"request_id", "list"}, {"protocol_version", 1}});
    expect(listing.at("state").as_string() == "idle", "idle before commit");
    expect(listing.at("prepared_deployments").as_array().size() == 1, "one prepared deployment");
    expect(json::serialize(listing).find(token) == std::string::npos, "listing does not reveal the token");

    // Commit with the wrong token fails; with the right token it activates.
    expect_error(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-1", 1, "ptok_wrong")), "PREPARE_TOKEN_INVALID", "wrong token");
    const auto committed = studio.send(token_request("COMMIT_DEPLOYMENT", "dep-1", 1, token));
    expect(committed.at("committed").as_bool() && committed.at("state").as_string() == "active", "commit: " + json::serialize(committed));
    expect(committed.at("configuration_digest") == prepared.at("configuration_digest"), "commit reports the prepared digest");
    expect(host->active_value == 2.0, "commit activated the staged configuration");

    const auto again = studio.send(token_request("COMMIT_DEPLOYMENT", "dep-1", 1, token));
    expect(again.at("committed").as_bool() && again.at("committed_at") == committed.at("committed_at"), "commit is idempotent");
    expect_error(studio.send(token_request("ABORT_DEPLOYMENT", "dep-1", 1, token)), "INVALID_REQUEST", "abort after commit");

    const auto active_listing = studio.send(json::object{{"type", "LIST_DEPLOYMENTS"}, {"request_id", "list"}, {"protocol_version", 1}});
    expect(active_listing.at("state").as_string() == "active" && active_listing.at("active_revision").to_number<std::uint64_t>() == 1,
           "listing shows the active revision");

    // base_revision must match the active revision.
    expect_error(studio.send(prepare_request("dep-2", 2, 0, constant_gain_fragment(3.0))), "REVISION_CONFLICT", "stale base");

    // A failed activation leaves the previous configuration active.
    const auto second = studio.send(prepare_request("dep-2", 2, 1, constant_gain_fragment(3.0)));
    host->fail_next_activation = true;
    expect_error(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-2", 2, second.at("prepare_token").as_string().c_str())),
                 "INTERNAL_ERROR", "failed activation");
    expect(host->active_value == 2.0, "previous configuration stays active after failed activation");
    expect(studio.send(json::object{{"type", "LIST_DEPLOYMENTS"}, {"request_id", "list"}, {"protocol_version", 1}}).at("active_revision").to_number<std::uint64_t>() == 1,
           "active revision unchanged after failed activation");

    // Two preparations on the same base: committing one supersedes the other.
    const auto a = studio.send(prepare_request("dep-3a", 3, 1, constant_gain_fragment(4.0)));
    const auto b = studio.send(prepare_request("dep-3b", 3, 1, constant_gain_fragment(5.0)));
    expect(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-3a", 3, a.at("prepare_token").as_string().c_str())).at("committed").as_bool(),
           "first commit");
    expect_error(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-3b", 3, b.at("prepare_token").as_string().c_str())),
                 "REVISION_CONFLICT", "superseded preparation");
    expect(host->active_value == 4.0, "superseded deployment did not activate");

    // Abort is idempotent.
    const auto c = studio.send(prepare_request("dep-4", 4, 3, constant_gain_fragment(6.0)));
    const std::string c_token = c.at("prepare_token").as_string().c_str();
    expect_error(studio.send(token_request("ABORT_DEPLOYMENT", "dep-4", 4, "ptok_wrong")), "PREPARE_TOKEN_INVALID", "abort wrong token");
    expect(studio.send(token_request("ABORT_DEPLOYMENT", "dep-4", 4, c_token)).at("aborted").as_bool(), "abort");
    expect(studio.send(token_request("ABORT_DEPLOYMENT", "dep-4", 4, c_token)).at("aborted").as_bool(), "repeated abort");
    expect_error(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-4", 4, c_token)), "PREPARE_TOKEN_INVALID", "commit after abort");
}

void test_prepare_expiry()
{
    auto host = std::make_shared<FakeHost>();
    s7::ControlPlane control{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                                s7::ControlPlaneOptions{.authorization = studio_authorization(),
                                                        .deployment_host = host,
                                                        .prepare_ttl = std::chrono::seconds(0)}};
    Client studio(control, verified_peer("s7_studio.cert.pem"));
    const auto prepared = studio.send(prepare_request("dep-x", 1, 0, constant_gain_fragment(1.0)));
    const std::string token = prepared.at("prepare_token").as_string().c_str();
    expect_error(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-x", 1, token)), "PREPARE_EXPIRED", "expired token");
    expect_error(studio.send(token_request("COMMIT_DEPLOYMENT", "dep-x", 1, token)), "PREPARE_EXPIRED", "expired token, again");
    expect(!host->active_value, "expired deployment did not activate");
}

void test_plaintext_data_requires_policy()
{
    // Validate against the credentials actually used for outgoing data, even
    // when this node gets its identity from its outbound TLS client.
    for (const bool client_identity : {false, true}) {
        auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
        const s7::transport::TlsConfig tls{.enabled = true,
            .cert_file = cert_path("s7_runtime_node.cert.pem"), .key_file = cert_path("s7_runtime_node.key.pem"),
            .ca_file = cert_path("s7_root_ca.cert.pem")};
        definition.server.enabled = !client_identity;
        definition.client.enabled = client_identity;
        if (client_identity) definition.client.tls = tls;
        else definition.server.tls = tls;
        definition.control = studio_authorization();
        definition.clock.assume_synchronized = true;
        auto diagram = diagram_on_node(constant_gain_fragment(2.0));
        const std::string other = "33333333-4444-5555-6666-777777777777";
        diagram["runtime_nodes"].as_array().push_back(json::object{{"node_uuid", other}, {"endpoint", "ws://127.0.0.1:9003"}});
        diagram["schema"].as_object()["elements"].as_array()[0].as_object()["node"] = other;
        expect(s7::deployment::insert_network_boundaries(diagram).errors.empty() &&
                   s7::deployment::plan_causal_schedule(diagram).empty(),
               "policy test boundaries placed and planned");
        auto request = prepare_request("plaintext-policy", 1, 0, constant_gain_fragment(2.0));
        auto& configuration = request["deployment"].as_object()["configuration"].as_object();
        configuration["diagram"] = std::move(diagram);
        configuration.erase("configuration_digest");
        configuration["configuration_digest"] = s7::configuration_digest(configuration);
        const auto state_dir = make_temp_state_dir("plaintext-policy");
        {
            s7::RuntimeService service{definition, state_dir};
            service.initialize_graph();
            const auto response = json::parse(service.handle_control_request_json(verified_peer("s7_studio.cert.pem"), json::serialize(request))).as_object();
            expect(response.at("prepare_status").as_string() == "NOT_READY" &&
                   json::serialize(response).find("Plaintext data endpoints require explicit") != std::string::npos,
                   "plaintext peer refused during prepare with either TLS credential source: " + json::serialize(response));
        }
        std::filesystem::remove_all(state_dir);
    }
}

// End to end: a runtime node over mTLS, deployed by the pinned Studio.
void test_runtime_deployment_over_mtls()
{
    auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
    definition.server.enabled = true;
    definition.server.port = 0; // a free port
    definition.server.tls = {.enabled = true,
                             .cert_file = cert_path("s7_runtime_node.cert.pem"),
                             .key_file = cert_path("s7_runtime_node.key.pem"),
                             .ca_file = cert_path("s7_root_ca.cert.pem"),
                             .require_client_cert = true};
    definition.control = studio_authorization();
    definition.clock.assume_synchronized = true;

    const auto state_dir = make_temp_state_dir("deploy");
    {
        s7::RuntimeService service{definition, state_dir};
        service.initialize_graph();
        const auto port = service.start_websocket_server();
        service.step();
        expect(service.active_real_output("gain") == 1.0, "initial graph runs");

        auto client_for = [port](const std::string& name, const std::string& ca) {
            auto client = std::make_unique<s7::transport::BeastRuntimeNetEndpoint>();
            client->configure_client("wss://127.0.0.1:" + std::to_string(port),
                                     {.enabled = true,
                                      .cert_file = cert_path(name + ".cert.pem"),
                                      .key_file = cert_path(name + ".key.pem"),
                                      .ca_file = cert_path(ca)});
            return client;
        };
        auto send = [](s7::transport::BeastRuntimeNetEndpoint& client, const json::object& request) {
            return json::parse(client.request_control_json(json::serialize(request))).as_object();
        };

        const auto request = prepare_request("dep-live", 1, 0, constant_gain_fragment(5.0));

        // A valid runtime-node certificate is authenticated but not authorized.
        auto node_client = client_for("s7_runtime_node", "s7_root_ca.cert.pem");
        expect_error(send(*node_client, request), "UNAUTHORIZED", "runtime-node certificate over mTLS");

        // A Studio-role certificate from an untrusted CA cannot complete the handshake.
        bool untrusted_rejected = false;
        try {
            auto untrusted = client_for("s7_untrusted_studio", "s7_root_ca.cert.pem");
            const auto response = send(*untrusted, request);
            untrusted_rejected = response.at("type").as_string() == "ERROR";
        } catch (const std::exception&) {
            untrusted_rejected = true;
        }
        expect(untrusted_rejected, "untrusted Studio certificate is rejected");

        auto studio_client = client_for("s7_studio", "s7_root_ca.cert.pem");
        const auto prepared = send(*studio_client, request);
        expect(prepared.at("prepare_status").as_string() == "READY", "prepare over mTLS: " + json::serialize(prepared));
        service.step();
        expect(service.active_real_output("gain") == 1.0, "prepared graph is not active yet");

        // A diagram with nothing placed on this node is not for it.
        const auto elsewhere = send(*studio_client, prepare_request("dep-elsewhere", 1, 0, constant_gain_fragment(7.0), std::nullopt,
                                                                    "99999999-0000-4000-8000-000000000000"));
        expect(elsewhere.at("prepare_status").as_string() == "NOT_READY", "a diagram without this node is NOT_READY");

        // A graph that does not compile is NOT_READY and changes nothing.
        auto unknown = constant_gain_fragment(7.0);
        unknown["elements"].as_array()[1].as_object()["type"] = "NoSuchElement";
        const auto not_ready = send(*studio_client, prepare_request("dep-bad", 1, 0, unknown));
        expect(not_ready.at("prepare_status").as_string() == "NOT_READY", "unknown element type is NOT_READY");

        const auto committed = send(*studio_client, token_request("COMMIT_DEPLOYMENT", "dep-live", 1,
                                                                  prepared.at("prepare_token").as_string().c_str()));
        expect(committed.at("committed").as_bool(), "commit over mTLS: " + json::serialize(committed));
        service.step();
        expect(service.active_real_output("gain") == 5.0, "committed graph is the running graph");
        expect(service.step_count() == 1, "the new graph starts at step 0");
    }
    std::filesystem::remove_all(state_dir);
}

} // namespace

void test_stream_status_and_recovery()
{
    auto network = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
    int recoveries = 0;
    s7::ControlPlane control{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                                s7::ControlPlaneOptions{.authorization = studio_authorization(),
                                                        .network = network,
                                                        .on_stream_recovered = [&recoveries] { ++recoveries; },
                                                        .execution_status = [] {
                                                            return json::object{{"inexact_retry_faults", 1},
                                                                {"last_inexact_elements", json::array{"oscillator"}}};
                                                        }}};
    s7::stream::StreamConfig config;
    config.stream_id = s7::wire::parse_stream_id("5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a");
    config.max_wait = std::chrono::milliseconds(20);
    const auto consumer = network->open_consumer(config);
    double value = 0;
    expect(network->receive(consumer, &value, 1).fault == s7::stream::FaultCode::Underrun, "consumer starves");

    const json::object status_request{{"type", "GET_STREAM_STATUS"}, {"request_id", "st-1"}, {"protocol_version", 1}};
    auto status = Client(control, ControlPeer{}).send(status_request);
    expect(status.at("type").as_string() == "STREAM_STATUS", "stream status is read-only");
    // ADR-029: the node reports whether resuming after recovery can be exact.
    expect(status.at("execution").as_object().at("inexact_retry_faults").to_number<int>() == 1 &&
               status.at("execution").as_object().at("last_inexact_elements").as_array().at(0).as_string() == "oscillator",
           "execution status reported: " + json::serialize(status));
    const auto& stream = status.at("streams").as_array().at(0).as_object();
    expect(stream.at("stream_id").as_string() == "5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a" &&
               stream.at("role").as_string() == "consumer" && stream.at("data_type").as_string() == "F64" &&
               stream.at("state").as_string() == "faulted" && stream.at("fault").as_string() == "UNDERRUN",
           "faulted stream reported: " + json::serialize(stream));

    json::object recover{{"type", "RECOVER_STREAM"}, {"request_id", "rec-1"}, {"protocol_version", 1},
                         {"stream_id", "5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a"}};
    expect_error(Client(control, ControlPeer{}).send(recover), "UNAUTHORIZED", "recovery needs Studio authority");
    expect(recoveries == 0, "refused recovery does not resume stepping");
    const auto recovered = Client(control, verified_peer("s7_studio.cert.pem")).send(recover);
    expect(recovered.at("type").as_string() == "RECOVER_STREAM_RESULT" && recovered.at("recovered").as_bool(),
           "Studio recovers the stream");
    expect(recoveries == 1, "recovery resumes stepping");
    status = Client(control, ControlPeer{}).send(status_request);
    expect(status.at("streams").as_array().at(0).as_object().at("state").as_string() == "active", "stream active again");
    const auto& recent = status.at("streams").as_array().at(0).as_object().at("recent_faults").as_array();
    expect(recent.size() == 1 && recent.at(0).as_object().at("code").as_string() == "UNDERRUN",
           "the recovered fault stays reported: " + json::serialize(recent));

    recover["stream_id"] = "00000000-0000-4000-8000-000000000000";
    expect(!Client(control, verified_peer("s7_studio.cert.pem")).send(recover).at("recovered").as_bool(), "unknown stream");
    expect(recoveries == 1, "nothing recovered, nothing resumed");
    recover["stream_id"] = "not-a-uuid";
    expect_error(Client(control, verified_peer("s7_studio.cert.pem")).send(recover), "INVALID_REQUEST", "malformed stream id");
}

// Records what it is given to run; fails staging on request.
class RecordingHost final : public s7::DeploymentHost {
public:
    struct Staged final : s7::StagedConfiguration {
        json::object schema;
        std::vector<s7::transport::DataPeer> peers;
        std::optional<std::int64_t> model_time_step_ns;
    };
    auto stage(const s7::NodePart& part) -> std::unique_ptr<s7::StagedConfiguration> override
    {
        if (fail) {
            throw std::invalid_argument("device busy");
        }
        ++prepared;
        auto staged = std::make_unique<Staged>();
        staged->schema = part.schema;
        staged->peers = part.data_peers;
        staged->model_time_step_ns = part.model_time_step_ns;
        return staged;
    }
    void activate(s7::StagedConfiguration& staged, const s7::DeploymentActivation activation) override
    {
        active = dynamic_cast<Staged&>(staged).schema;
        peers = dynamic_cast<Staged&>(staged).peers;
        model_time_step_ns = dynamic_cast<Staged&>(staged).model_time_step_ns;
        activate_at_ns = activation.at_utc_ns;
        grid_origin_ns = activation.grid_origin_utc_ns;
    }
    auto execution_state() const -> std::string override { return "not_stepping"; }

    bool fail{false};
    int prepared{0};
    std::optional<json::object> active;
    std::vector<s7::transport::DataPeer> peers;
    std::optional<std::int64_t> model_time_step_ns;
    std::optional<std::int64_t> activate_at_ns;
    std::optional<std::int64_t> grid_origin_ns;
};

void test_deploy_client()
{
    constexpr const char* kOther = "33333333-4444-5555-6666-777777777777";
    auto host_a = std::make_shared<RecordingHost>();
    auto host_b = std::make_shared<RecordingHost>();
    s7::ControlPlane node_a{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                               s7::ControlPlaneOptions{.authorization = studio_authorization(), .deployment_host = host_a, .clock_sync = assumed_clock}};
    s7::ControlPlane node_b{s7::ControlNodeDescriptor{.node_uuid = kOther},
                               s7::ControlPlaneOptions{.authorization = studio_authorization(), .deployment_host = host_b, .clock_sync = assumed_clock}};
    std::map<std::string, s7::ControlPlane*> by_endpoint{{"wss://a", &node_a}, {"wss://b", &node_b}};
    auto request = [&](const s7::deployment::RuntimeNode& node, const json::object& message) {
        return Client(*by_endpoint.at(node.endpoint), verified_peer("s7_studio.cert.pem")).send(message);
    };

    auto diagram = json::parse(R"json({
        "document_kind": "s7.diagram",
        "runtime_nodes": [
            { "node_uuid": "11111111-2222-3333-4444-555555555555", "endpoint": "wss://a" },
            { "node_uuid": "33333333-4444-5555-6666-777777777777", "endpoint": "wss://b" }
        ],
        "schema": {
            "name": "pair",
            "elements": [
                { "id": "source", "type": "Constant", "params": { "value": 4.0 }, "node": "11111111-2222-3333-4444-555555555555" },
                { "id": "gain", "type": "Gain", "params": { "factor": 2.0 }, "node": "33333333-4444-5555-6666-777777777777" }
            ],
            "connections": [ { "from_element": "source", "from_port": 0, "to_element": "gain", "to_port": 0 } ]
        },
        "dt": 0.001
    })json").as_object();
    // Drawn with a wire between the nodes; the explicit editing action places the boundary.
    expect(s7::deployment::insert_network_boundaries(diagram).errors.empty(), "boundary placed");
    const auto params_of = [](const json::object& d, const std::string& id) -> json::object {
        for (const auto& e : d.at("schema").as_object().at("elements").as_array())
            if (e.as_object().at("id").as_string() == id) return e.as_object().at("params").as_object();
        throw std::runtime_error("no element " + id);
    };
    const auto set_boundaries = [](json::object& d, const std::function<void(json::object&)>& change) {
        for (auto& e : d["schema"].as_object()["elements"].as_array()) {
            const auto type = std::string(e.as_object().at("type").as_string());
            if (type == "NetSink" || type == "NetSource") change(e.as_object()["params"].as_object());
        }
    };

    // A node that cannot run its part: nothing is committed, the other preparation is aborted.
    host_b->fail = true;
    auto failed = s7::deployment::deploy_diagram(diagram, request);
    expect(!failed.committed && failed.nodes.size() == 2, "deployment fails as a whole");
    expect(failed.nodes[0].status == "ready" && failed.nodes[1].status == "not_ready" &&
               failed.nodes[1].message.find("device busy") != std::string::npos,
           "per-node outcome reported: " + failed.nodes[1].message);
    expect(!host_a->active && !host_b->active, "nothing activated");
    const json::object list{{"type", "LIST_DEPLOYMENTS"}, {"request_id", "l"}, {"protocol_version", 1}};
    const auto history = Client(node_a, ControlPeer{}).send(list);
    expect(history.at("prepared_deployments").as_array().empty() &&
               history.at("history").as_array().back().as_object().at("outcome").as_string() == "aborted",
           "the ready node's preparation was aborted");

    host_b->fail = false;
    const auto deployed = s7::deployment::deploy_diagram(diagram, request);
    expect(deployed.committed && deployed.revision == 1, "deployed to both nodes");
    expect(host_a->active && host_b->active, "both nodes run their part");
    expect(host_b->peers == std::vector<s7::transport::DataPeer>{{"wss://a", kNodeUuid}}, "the consumer connects to the producer");
    const auto& b_elements = host_b->active->at("elements").as_array();
    expect(b_elements.size() == 2 && b_elements[1].as_object().at("type").as_string() == "NetSource", "B consumes a stream");
    expect(host_a->model_time_step_ns == 1'000'000 && host_b->model_time_step_ns == 1'000'000, "the nodes step in the diagram's model time");
    expect(deployed.activate_at_ns && host_a->activate_at_ns == deployed.activate_at_ns && host_b->activate_at_ns == deployed.activate_at_ns,
           "both nodes start the revision at the same moment");
    {
        auto commit = json::object{{"type", "COMMIT_DEPLOYMENT"}, {"request_id", "c"}, {"protocol_version", 1}, {"deployment_id", "x"},
                                   {"revision", 9}, {"prepare_token", std::string(64, '0')},
                                   {"activate_at_ns", s7::clock::utc_now_ns() + 61'000'000'000}};
        expect_error(Client(node_a, verified_peer("s7_studio.cert.pem")).send(commit), "INVALID_REQUEST", "activation over 60 s ahead");
    }
    const auto stream = params_of(deployed.diagram, "source_send");
    expect(stream.at("sample_rate") == json::array{1000, 1} && stream.at("timestamps") == json::array{"MODEL_TIME"},
           "the stream is sampled at 1 / dt in model time: " + json::serialize(stream));

    const json::object get{{"type", "GET_NETWORK_CONFIGURATION"}, {"request_id", "g"}, {"protocol_version", 1}};
    const auto configuration = Client(node_b, ControlPeer{}).send(get);
    expect(configuration.at("type").as_string() == "NETWORK_CONFIGURATION" && configuration.at("revision").to_number<std::uint64_t>() == 1 &&
               configuration.at("diagram").as_object().at("schema") == deployed.diagram.at("schema") &&
               configuration.at("configuration_digest").as_string() == deployed.configuration_digest,
           "the node returns the deployed diagram");

    // The next deployment builds on both nodes' active revision and keeps the stream.
    auto next = deployed.diagram;
    next["schema"].as_object()["elements"].as_array()[1].as_object()["params"].as_object()["factor"] = 3.0;
    const auto again = s7::deployment::deploy_diagram(next, request);
    expect(again.committed && again.revision == 2, "redeployed at revision 2");
    expect(params_of(again.diagram, "source_send").at("stream_id") == stream.at("stream_id") && !again.diagram.contains("streams"),
           "the stream keeps its id; nothing is generated");
    auto old_revision = get;
    old_revision["revision"] = 1;
    expect_error(Client(node_b, ControlPeer{}).send(old_revision), "REVISION_NOT_FOUND", "only the active revision is retained");

    // NODE_INFO advertises the data protocol and the clock domains.
    const auto info = Client(node_b, ControlPeer{}).send(json::object{{"type", "GET_NODE_INFO"}, {"request_id", "i"}, {"protocol_version", 1}});
    json::array all_types;
    for (const auto type : s7::kAllSignalTypes) {
        all_types.emplace_back(s7::signal_type_name(type));
    }
    expect(info.at("causal_schedule_versions") == json::array{1}, "static schedule capability advertised");
    expect(info.at("data_protocol") == json::object{{"packet_versions", json::array{1}},
                                                    {"extensions", json::array{"0x0002", "0x8001"}},
                                                    {"signal_types", all_types},
                                                    {"array_streams", json::array{1}}},
           "data protocol advertised: " + json::serialize(info.at("data_protocol")));
    expect(info.at("clock_domains").as_array().size() == 2 && info.at("clock_domains").as_array()[1].as_object().at("id").as_string() == "utc",
           "a synchronized clock is the shared utc domain");
    expect(info.at("clock_sync").as_object().at("usable").as_bool() && info.at("clock_sync").as_object().at("source").as_string() == "assumed",
           "clock synchronization reported");

    // A clock beyond its error bound, or not synchronized, is the node's own domain.
    for (const auto& sync : {s7::clock::SyncStatus{.synchronized = true, .max_error_ns = 300'000'000, .source = "kernel"},
                             s7::clock::SyncStatus{.synchronized = false, .source = "kernel"}}) {
        s7::ControlPlane drifting{s7::ControlNodeDescriptor{.node_uuid = kOther},
                                     s7::ControlPlaneOptions{.clock_sync = [sync] { return sync; }, .max_clock_error_ns = 250'000'000}};
        const auto drifting_info =
            Client(drifting, ControlPeer{}).send(json::object{{"type", "GET_NODE_INFO"}, {"request_id", "i"}, {"protocol_version", 1}});
        expect(!drifting_info.at("clock_sync").as_object().at("usable").as_bool() &&
                   drifting_info.at("clock_domains").as_array()[1].as_object().at("id").as_string() == std::string("node:") + kOther + ":utc",
               "an unusable clock is not the utc domain");
    }
    const auto kernel = s7::clock::read_kernel_sync();
    expect(kernel.source == "kernel" && kernel.max_error_ns >= 0 && kernel.estimated_error_ns >= 0, "the kernel's NTP state is read");

    // Nodes without a common data protocol are refused before anything is prepared.
    const auto prepared_before = host_b->prepared;
    auto refuse_with = [&](const std::function<void(json::object&)>& alter, const json::object& to_deploy, const std::string& expected) {
        auto altered = [&](const s7::deployment::RuntimeNode& node, const json::object& message) {
            auto response = request(node, message);
            if (node.endpoint == "wss://b" && response.at("type").as_string() == "NODE_INFO") {
                alter(response);
            }
            return response;
        };
        const auto refused = s7::deployment::deploy_diagram(to_deploy, altered);
        expect(!refused.committed && !refused.errors.empty() && refused.errors.front().find(expected) != std::string::npos,
               "refused (" + expected + "): " + (refused.errors.empty() ? std::string() : refused.errors.front()));
        expect(host_b->prepared == prepared_before, "nothing prepared");
    };
    refuse_with([](json::object& response) { response.erase("data_protocol"); }, again.diagram, "does not advertise its data protocol");
    refuse_with([](json::object& response) { response.erase("causal_schedule_versions"); }, again.diagram, "does not support causal schedule v1");
    refuse_with([](json::object& response) { response["causal_schedule_versions"] = json::array{2}; }, again.diagram, "does not support causal schedule v1");
    refuse_with(
        [](json::object& response) {
            response["clock_domains"].as_array()[1].as_object()["id"] = std::string("node:") + kOther + ":utc";
            response["clock_sync"].as_object()["usable"] = false;
        },
        again.diagram, "is not synchronized");
    refuse_with([](json::object& response) { response["data_protocol"].as_object()["packet_versions"] = json::array{2}; }, again.diagram,
                "share no data packet version");
    auto untimed = again.diagram;
    untimed.erase("dt"); // per-packet timestamps
    set_boundaries(untimed, [](json::object& p) { p.erase("sample_rate"); p["timestamps"] = json::array{"PROCESSING_TIME"}; });
    refuse_with([](json::object& response) { response["data_protocol"].as_object()["extensions"] = json::array{}; }, untimed,
                "does not support (extension 0x8001)");

    // CI12 (added after the original v1 catalog, ADR-023) is deployed on a
    // stream only when both ends list it in data_protocol.signal_types; a node
    // listing no types has the original catalog only.
    auto ci12 = again.diagram;
    set_boundaries(ci12, [](json::object& p) { p["type"] = "CI12"; });
    auto& ci12_elements = ci12["schema"].as_object()["elements"].as_array();
    ci12_elements[0].as_object()["params"] = json::object{{"type", "CI12"}, {"value", json::array{2047, -2048}}};
    ci12_elements[1].as_object()["type"] = "Delay";
    ci12_elements[1].as_object()["params"] = json::object{};
    auto refuse_ci12 = [&](const std::function<void(json::object&)>& alter, const std::string& what) {
        auto altered = [&](const s7::deployment::RuntimeNode& node, const json::object& message) {
            auto response = request(node, message);
            if (node.endpoint == "wss://b" && response.at("type").as_string() == "NODE_INFO") {
                alter(response);
            }
            return response;
        };
        const auto refused = s7::deployment::deploy_diagram(ci12, altered);
        const std::string expected = "carries CI12, which node 33333333-4444-5555-6666-777777777777 does not transport";
        expect(!refused.committed && !refused.errors.empty() && refused.errors.front().find(expected) != std::string::npos,
               what + ": " + (refused.errors.empty() ? std::string() : refused.errors.front()));
        expect(host_b->prepared == prepared_before, what + ": nothing prepared");
    };
    refuse_ci12([](json::object& response) { response["data_protocol"].as_object().erase("signal_types"); },
                "a node listing no types has only the original catalog");
    refuse_ci12(
        [](json::object& response) {
            json::array original;
            for (const auto type : s7::kAllSignalTypes) {
                if (s7::wire::in_original_type_catalog(type)) {
                    original.emplace_back(s7::signal_type_name(type));
                }
            }
            response["data_protocol"].as_object()["signal_types"] = std::move(original);
        },
        "a node without CI12 in its list");
    {
        // The same node without signal_types still takes original-catalog streams.
        auto altered = [&](const s7::deployment::RuntimeNode& node, const json::object& message) {
            auto response = request(node, message);
            if (node.endpoint == "wss://b" && response.at("type").as_string() == "NODE_INFO") {
                response["data_protocol"].as_object().erase("signal_types");
            }
            return response;
        };
        const auto original = s7::deployment::deploy_diagram(again.diagram, altered);
        expect(original.committed, "an F64 stream deploys to a node that lists no types");
    }
    const auto with_ci12 = s7::deployment::deploy_diagram(ci12, request);
    expect(with_ci12.committed, "both ends list CI12: deployed");
    expect(params_of(with_ci12.diagram, "source_send").at("type") == "CI12", "the stream carries CI12");

    // An endpoint answering as another node is refused before anything is prepared.
    by_endpoint["wss://b"] = &node_a;
    const auto wrong = s7::deployment::deploy_diagram(again.diagram, request);
    expect(!wrong.committed && !wrong.errors.empty() && wrong.errors.front().find("not 33333333") != std::string::npos,
           "node identity checked: " + (wrong.errors.empty() ? std::string() : wrong.errors.front()));
}

// The active deployment survives a restart of the node; a damaged record is
// reported and not run.
void test_deployment_survives_restart()
{
    const auto storage = make_temp_state_dir("restore");
    auto diagram = json::parse(R"json({
        "document_kind": "s7.diagram",
        "runtime_nodes": [ { "node_uuid": "11111111-2222-3333-4444-555555555555", "endpoint": "wss://a" } ],
        "schema": { "name": "single", "elements": [
            { "id": "c", "type": "Constant", "params": { "value": 5.0 }, "node": "11111111-2222-3333-4444-555555555555" } ] },
        "dt": 0.01
    })json").as_object();
    const json::object list{{"type", "LIST_DEPLOYMENTS"}, {"request_id", "l"}, {"protocol_version", 1}};
    auto make_node = [&](const std::shared_ptr<RecordingHost>& host) {
        return std::make_unique<s7::ControlPlane>(
            s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
            s7::ControlPlaneOptions{.storage_dir = storage, .authorization = studio_authorization(), .deployment_host = host,
                                    .clock_sync = assumed_clock});
    };
    auto deploy_to = [&](s7::ControlPlane& node, const json::object& what) {
        return s7::deployment::deploy_diagram(what, [&](const s7::deployment::RuntimeNode&, const json::object& message) {
            return Client(node, verified_peer("s7_studio.cert.pem")).send(message);
        });
    };

    {
        auto host = std::make_shared<RecordingHost>();
        auto node = make_node(host);
        expect(node->restore_deployment() == s7::ControlPlane::RestoreOutcome::NothingPersisted, "nothing to restore at first");
        const auto deployed = deploy_to(*node, diagram);
        expect(deployed.committed && deployed.revision == 1, "deployed");
        expect(std::filesystem::exists(storage / "deployment.json"), "the commit is persisted");
    }

    // The restarted node runs the same deployment at the same revision.
    {
        auto host = std::make_shared<RecordingHost>();
        auto node = make_node(host);
        expect(node->restore_deployment() == s7::ControlPlane::RestoreOutcome::Restored, "restored");
        expect(host->active && host->active->at("elements").as_array().at(0).as_object().at("id").as_string() == "c",
               "the restored graph runs");
        expect(host->model_time_step_ns == 10'000'000, "with its model time");
        const auto first_activation = s7::parse_json_precise([&] {
                                          std::ifstream in(storage / "deployment.json");
                                          return std::string(std::istreambuf_iterator<char>(in), {});
                                      }())
                                          .as_object()
                                          .at("activate_at_ns")
                                          .as_int64();
        expect(host->activate_at_ns && *host->activate_at_ns >= first_activation &&
                   (*host->activate_at_ns - first_activation) % 10'000'000 == 0 &&
                   *host->activate_at_ns <= std::max(first_activation, s7::clock::utc_now_ns() + 10'000'000),
               "the restored graph resumes on the deployment's grid, at its next slot");
        const auto listed = Client(*node, ControlPeer{}).send(list);
        expect(listed.at("active_revision").to_number<std::uint64_t>() == 1 &&
                   listed.at("active_deployment").as_object().at("restored").as_bool() &&
                   listed.at("history").as_array().back().as_object().at("outcome").as_string() == "restored",
               "reported as restored at revision 1: " + json::serialize(listed));
        const auto configuration =
            Client(*node, ControlPeer{}).send(json::object{{"type", "GET_NETWORK_CONFIGURATION"}, {"request_id", "g"}, {"protocol_version", 1}});
        expect(configuration.at("revision").to_number<std::uint64_t>() == 1, "the deployed diagram is available again");

        // The next deployment builds on the restored revision.
        auto next = diagram;
        next["schema"].as_object()["elements"].as_array()[0].as_object()["params"].as_object()["value"] = 6.0;
        const auto again = deploy_to(*node, next);
        expect(again.committed && again.revision == 2, "redeployed on top of the restored revision");
    }

    // Restore an old fractional grid without reanchoring it to a rounded period.
    {
        const auto file = storage / "deployment.json";
        auto record = s7::parse_json_precise([&] {
            std::ifstream input(file);
            return std::string(std::istreambuf_iterator<char>(input), {});
        }()).as_object();
        auto& config = record.at("configuration").as_object();
        config.at("diagram").as_object()["dt"] = 1.0 / 44100.0;
        config.erase("configuration_digest");
        config["configuration_digest"] = s7::configuration_digest(config);
        const auto origin = s7::clock::utc_now_ns() - 3'600'123'456'789;
        record["activate_at_ns"] = origin;
        std::ofstream(file) << json::serialize(record);

        auto host = std::make_shared<RecordingHost>();
        auto node = make_node(host);
        const auto before = s7::clock::utc_now_ns();
        expect(node->restore_deployment() == s7::ControlPlane::RestoreOutcome::Restored, "restored a 44.1 kHz deployment");
        expect(host->activate_at_ns.has_value(), "restoration schedules an activation");
        const auto offset = *host->activate_at_ns - origin;
        const auto rate = s7::Rate{44100, 1};
        expect(host->grid_origin_ns == origin &&
                   offset == rate.step_time_ns(rate.first_step_at_ns(offset)) &&
                   *host->activate_at_ns >= before &&
                   *host->activate_at_ns <= s7::clock::utc_now_ns() + rate.step_time_ns(1),
               "restore retains the original epoch and chooses its next exact slot");

        std::ofstream(storage / "node_uuid.txt") << kNodeUuid << '\n';
        auto startup = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
        startup.simulation = {.enabled = true, .periods = 1, .sample_rate_hz = 100, .frequency_hz = 10.0};
        startup.execution.step_rate_hz = 80.0;
        startup.clock.assume_synchronized = true;
        const std::atomic<bool> stop{false};
        std::ostringstream out;
        std::ostringstream err;
        {
            s7::RuntimeService service{startup, storage};
            service.initialize_graph();
            expect(!service.run_startup_simulation({}), "a restored deployment skips the startup simulation");
            expect(service.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(20), out, err).steps > 0 &&
                       service.pacing().origin_utc_ns == origin && service.pacing().grid_slot_offset > 0,
                   "the running graph uses the original clock phase and skips the missed slots");
        }
        // A restored graph may still be waiting for activation when startup starts.
        record["activate_at_ns"] = s7::clock::utc_now_ns() + 1'000'000'000;
        std::ofstream(file) << json::serialize(record);
        {
            s7::RuntimeService service{startup, storage};
            service.initialize_graph();
            expect(!service.run_startup_simulation({}), "a pending restored deployment skips the startup simulation");
            expect(service.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(20), out, err).steps == 0 &&
                       service.step_count() == 0, "serving waits for the restored activation");
        }
    }

    // A damaged record is not run.
    {
        const auto path = storage / "deployment.json";
        auto record = json::parse([&] {
                          std::ifstream in(path);
                          return std::string(std::istreambuf_iterator<char>(in), {});
                      }())
                          .as_object();
        record["configuration"].as_object()["diagram"].as_object()["schema"].as_object()["name"] = "tampered";
        std::ofstream(path, std::ios::trunc) << json::serialize(record);
        auto host = std::make_shared<RecordingHost>();
        auto node = make_node(host);
        expect(node->restore_deployment() == s7::ControlPlane::RestoreOutcome::Failed, "a damaged record fails to restore");
        expect(!host->active, "nothing runs");
        const auto listed = Client(*node, ControlPeer{}).send(list);
        const auto& last = listed.at("history").as_array().back().as_object();
        expect(listed.at("active_revision").to_number<std::uint64_t>() == 0 && last.at("outcome").as_string() == "restore_failed" &&
                   last.at("revision").to_number<std::uint64_t>() == 2 &&
                   last.at("message").as_string().find("configuration_digest") != std::string::npos,
               "reported: " + json::serialize(last));
    }

    // A commit whose record cannot be written stays active and says so in the
    // history (SECURITY_TODO S4): it will not be restored after a restart.
    {
        std::filesystem::remove(storage / "deployment.json");
        std::filesystem::create_directories(storage / "deployment.json.tmp"); // the atomic write cannot create its file
        auto host = std::make_shared<RecordingHost>();
        auto node = make_node(host);
        const auto deployed = deploy_to(*node, diagram);
        expect(deployed.committed, "committed although its record cannot be written");
        const auto listed = Client(*node, ControlPeer{}).send(list);
        const auto& last = listed.at("history").as_array().back().as_object();
        expect(last.at("outcome").as_string() == "committed" &&
                   last.at("message").as_string().find("not persisted") != std::string::npos,
               "the failed write is reported: " + json::serialize(last));
        std::filesystem::remove(storage / "deployment.json.tmp");
    }
    std::filesystem::remove_all(storage);
}

void test_base64url()
{
    std::vector<std::uint8_t> bytes;
    for (int length = 0; length < 12; ++length) {
        const auto text = s7::encode_base64url(bytes);
        expect(text.find('=') == std::string::npos && s7::decode_base64url(text) == bytes, "round trip of " + std::to_string(length) + " bytes");
        bytes.push_back(static_cast<std::uint8_t>(0xF0 + length));
    }
    expect(s7::encode_base64url(std::vector<std::uint8_t>{0xFB, 0xFF}) == "-_8", "url alphabet, no padding");
    expect(!s7::decode_base64url("-_8=") && !s7::decode_base64url("a+b/") && !s7::decode_base64url("A") && !s7::decode_base64url("-_9"),
           "padding, the standard alphabet, impossible lengths and spare bits are refused");
}

// A diagram of n constants on this node (about 100 bytes per element).
json::object constants_diagram(const std::size_t n, const std::string& endpoint)
{
    json::array elements;
    for (std::size_t i = 0; i < n; ++i) {
        elements.push_back(json::object{{"id", "c" + std::to_string(i)},
                                        {"type", "Constant"},
                                        {"params", json::object{{"value", static_cast<double>(i)}}},
                                        {"node", kNodeUuid}});
    }
    return json::object{
        {"document_kind", "s7.diagram"},
        {"runtime_nodes", json::array{json::object{{"node_uuid", kNodeUuid}, {"endpoint", endpoint}}}},
        {"schema", json::object{{"name", "constants"}, {"elements", std::move(elements)}}},
        {"dt", 1.0},
    };
}

// Configurations larger than a node takes directly arrive in chunks.
void test_chunked_transfer()
{
    auto host = std::make_shared<RecordingHost>();
    s7::ControlPlane node{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                             s7::ControlPlaneOptions{.authorization = studio_authorization(),
                                                     .deployment_host = host,
                                                     .max_configuration_bytes = 2048,
                                                     .max_chunk_bytes = 512,
                                                     .max_transfer_bytes = 1024 * 1024,
                                                     .clock_sync = assumed_clock}};
    Client studio(node, verified_peer("s7_studio.cert.pem"));
    const auto info = studio.send(json::object{{"type", "GET_NODE_INFO"}, {"request_id", "i"}, {"protocol_version", 1}});
    expect(info.at("control_limits") == json::object{{"max_configuration_bytes", 2048}, {"max_chunk_bytes", 512}, {"max_transfer_bytes", 1024 * 1024}},
           "limits advertised: " + json::serialize(info.at("control_limits")));

    // The deployment client sends a large configuration in chunks.
    const auto diagram = constants_diagram(40, "wss://a");
    std::map<std::string, int> sent;
    const auto deployed = s7::deployment::deploy_diagram(diagram,
                                                         [&](const s7::deployment::RuntimeNode&, const json::object& message) {
                                                             ++sent[std::string(message.at("type").as_string())];
                                                             return studio.send(message);
                                                         });
    expect(deployed.committed, "deployed by chunked transfer: " + (deployed.errors.empty() ? std::string() : deployed.errors.front()));
    expect(sent["BEGIN_CONFIGURATION_TRANSFER"] == 1 && sent["CONFIGURATION_CHUNK"] > 4 && sent["END_CONFIGURATION_TRANSFER"] == 1,
           "sent in " + std::to_string(sent["CONFIGURATION_CHUNK"]) + " chunks");
    expect(host->active && host->active->at("elements").as_array().size() == 40, "the node runs the whole configuration");

    // Directly, the same configuration is too large.
    json::object configuration{{"project_revision", "p"}, {"diagram", diagram}};
    configuration["configuration_digest"] = s7::configuration_digest(configuration);
    auto direct = json::object{{"type", "PREPARE_DEPLOYMENT"}, {"request_id", "d"}, {"protocol_version", 1},
                               {"deployment", json::object{{"deployment_id", "big"}, {"revision", 2}, {"base_revision", 1}, {"configuration", configuration}}}};
    expect_error(studio.send(direct), "CONFIGURATION_TOO_LARGE", "a direct configuration over the limit");

    // The transfer rules.
    const auto text = json::serialize(configuration);
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(text.data());
    auto message = [](const char* type, json::object fields) {
        fields["type"] = type;
        fields["request_id"] = "t";
        fields["protocol_version"] = 1;
        return fields;
    };
    auto begin = [&](const std::string& id, const std::uint64_t total, const std::string& digest) {
        return studio.send(message("BEGIN_CONFIGURATION_TRANSFER", {{"transfer_id", id}, {"total_bytes", total}, {"configuration_digest", digest}}));
    };
    auto chunk = [&](const std::string& id, const std::uint64_t index, const std::uint64_t offset, const std::size_t length) {
        return studio.send(message("CONFIGURATION_CHUNK", {{"transfer_id", id}, {"index", index}, {"offset", offset},
                                                           {"data", s7::encode_base64url({bytes + offset, length})}}));
    };
    auto end = [&](const std::string& id) { return studio.send(message("END_CONFIGURATION_TRANSFER", {{"transfer_id", id}})); };
    const auto digest = std::string(configuration.at("configuration_digest").as_string());

    expect_error(Client(node, ControlPeer{}).send(message("BEGIN_CONFIGURATION_TRANSFER", {{"transfer_id", "x"}, {"total_bytes", 10}, {"configuration_digest", digest}})),
                 "UNAUTHORIZED", "a transfer needs Studio authority");
    expect_error(begin("huge", 2 * 1024 * 1024, digest), "CONFIGURATION_TOO_LARGE", "declared size over max_transfer_bytes");
    expect(begin("t1", text.size(), digest).at("type").as_string() == "CONFIGURATION_TRANSFER_STARTED", "started");
    expect(begin("t1", text.size(), digest).at("type").as_string() == "CONFIGURATION_TRANSFER_STARTED", "BEGIN repeated");
    expect_error(begin("t1", text.size() + 1, digest), "TRANSFER_INVALID", "BEGIN repeated with other parameters");
    expect_error(chunk("t1", 1, 0, 512), "TRANSFER_INVALID", "a missing index");
    expect_error(chunk("t1", 0, 5, 512), "TRANSFER_INVALID", "an inconsistent offset");
    expect_error(chunk("t1", 0, 0, 513), "TRANSFER_INVALID", "a chunk over max_chunk_bytes");
    expect(chunk("t1", 0, 0, 512).at("received_bytes").to_number<std::uint64_t>() == 512, "chunk 0");
    expect(chunk("t1", 0, 0, 512).at("received_bytes").to_number<std::uint64_t>() == 512, "an identical repeat is accepted");
    expect_error(end("t1"), "TRANSFER_INVALID", "END before all bytes arrived");
    expect_error(studio.send(message("CONFIGURATION_CHUNK", {{"transfer_id", "t1"}, {"index", 1}, {"offset", 512}, {"data", "a+b/"}})),
                 "TRANSFER_INVALID", "data that is not base64url");
    expect_error(chunk("t1", 0, 0, 511), "TRANSFER_INVALID", "a conflicting repeat");
    expect_error(chunk("t1", 1, 512, 512), "TRANSFER_NOT_FOUND", "a conflicting repeat fails the transfer");

    // A complete transfer whose content does not match its digest fails.
    expect(begin("t2", text.size(), "sha256:" + std::string(64, '0')).at("type").as_string() == "CONFIGURATION_TRANSFER_STARTED", "t2");
    for (std::size_t offset = 0, index = 0; offset < text.size(); offset += 512, ++index) {
        expect(chunk("t2", index, offset, std::min<std::size_t>(512, text.size() - offset)).at("type").as_string() == "CONFIGURATION_CHUNK_ACCEPTED",
               "t2 chunk");
    }
    expect_error(end("t2"), "TRANSFER_INVALID", "a digest mismatch");

    auto by_transfer = direct;
    by_transfer["deployment"].as_object().erase("configuration");
    by_transfer["deployment"].as_object()["configuration_transfer_id"] = "t2";
    expect_error(studio.send(by_transfer), "TRANSFER_NOT_FOUND", "PREPARE from a failed transfer");
}

// A configuration accepted in chunks can be larger than one control message:
// reading it back is answered with RESOURCE_LIMIT, not a dropped connection.
void test_oversized_configuration_read_back()
{
    auto host = std::make_shared<RecordingHost>();
    s7::ControlPlane node{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
                          s7::ControlPlaneOptions{.authorization = studio_authorization(), .deployment_host = host, .clock_sync = assumed_clock}};
    Client studio(node, verified_peer("s7_studio.cert.pem"));
    const auto diagram = constants_diagram(30000, "wss://a");
    expect(json::serialize(diagram).size() > 2 * 1024 * 1024, "the diagram is large");
    const auto deployed = s7::deployment::deploy_diagram(diagram,
                                                         [&](const s7::deployment::RuntimeNode&, const json::object& message) {
                                                             return studio.send(message);
                                                         });
    expect(deployed.committed, "deployed: " + (deployed.errors.empty() ? std::string() : deployed.errors.front()));
    const auto read_back = node.handle_request_json(verified_peer("s7_studio.cert.pem"),
        json::serialize(json::object{{"type", "GET_NETWORK_CONFIGURATION"}, {"request_id", "big"}, {"protocol_version", 1}}));
    expect(read_back.size() <= s7::transport::kMaxControlMessageBytes, "the response fits one control message");
    const auto response = s7::parse_json_precise(read_back).as_object();
    expect_error(response, "RESOURCE_LIMIT", "an oversized read-back");
    expect(response.at("request_id") == "big", "the error answers the request");
}

// A configuration of about 2 MB reaches a runtime over mTLS in 1 MiB chunks
// (larger than a data message may be).
void test_large_deployment_over_mtls()
{
    auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
    definition.server.enabled = true;
    definition.server.port = 0;
    definition.server.tls = {.enabled = true,
                             .cert_file = cert_path("s7_runtime_node.cert.pem"),
                             .key_file = cert_path("s7_runtime_node.key.pem"),
                             .ca_file = cert_path("s7_root_ca.cert.pem"),
                             .require_client_cert = true};
    definition.control = studio_authorization();
    definition.clock.assume_synchronized = true;
    const auto state_dir = make_temp_state_dir("large");
    {
        s7::RuntimeService service{definition, state_dir};
        service.initialize_graph();
        const auto port = service.start_websocket_server();
        const auto diagram = constants_diagram(20000, "wss://127.0.0.1:" + std::to_string(port));
        expect(json::serialize(diagram).size() > 2'000'000, "the diagram is over 2 MB");
        s7::deployment::BeastControlRequester requester({.enabled = true,
                                                         .cert_file = cert_path("s7_studio.cert.pem"),
                                                         .key_file = cert_path("s7_studio.key.pem"),
                                                         .ca_file = cert_path("s7_root_ca.cert.pem")});
        const auto deployed = s7::deployment::deploy_diagram(
            diagram,
            [&](const s7::deployment::RuntimeNode& node, const json::object& message) { return requester(node, message); },
            s7::deployment::DeployOptions{.activation_delay = std::chrono::milliseconds(0)}); // activate as committed
        expect(deployed.committed, "a 2 MB diagram deployed: " + (deployed.errors.empty() ? std::string() : deployed.errors.front()));
        service.step();
        expect(service.active_real_output("c19999") == 19999.0, "the large graph runs");
    }
    std::filesystem::remove_all(state_dir);
}

// A node whose clock loses synchronization says so and records it on its streams.
void test_clock_loss()
{
    const auto state_dir = make_temp_state_dir("clock");
    {
        s7::RuntimeService service{s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0)), state_dir};
        auto sync = assumed_clock();
        service.set_clock_source([&sync] { return sync; });
        s7::stream::StreamConfig config;
        config.stream_id = s7::wire::parse_stream_id("5d4c3b2a-1f0e-4d9c-8b7a-6f5e4d3c2b1a");
        static_cast<void>(service.network_endpoint()->open_consumer(config));
        std::ostringstream log;
        expect(service.check_clock(log, true) && log.str().find("runtime.clock.usable=true") != std::string::npos, "synchronized at start");
        sync = {.synchronized = false, .max_error_ns = 16'000'000'000, .source = "kernel"};
        expect(!service.check_clock(log, true) && log.str().find("runtime.clock.usable=false") != std::string::npos, "the loss is printed");
        const auto statuses = service.network_endpoint()->stream_statuses();
        expect(statuses.size() == 1 && statuses.front().recent_faults.size() == 1 &&
                   statuses.front().recent_faults.front().code == s7::stream::FaultCode::ClockUnsynchronized &&
                   statuses.front().fault == s7::stream::FaultCode::None,
               "recorded on the stream without stopping it");
        const auto info = s7::parse_json_precise(service.handle_control_request_json(
            ControlPeer{}, R"({"type":"GET_NODE_INFO","request_id":"i","protocol_version":1})")).as_object();
        expect(!info.at("clock_sync").as_object().at("usable").as_bool(), "NODE_INFO shows the clock unusable");
        expect(!service.check_clock(log, true) && service.network_endpoint()->stream_statuses().front().recent_faults.size() == 1,
               "recorded once per loss");
    }
    std::filesystem::remove_all(state_dir);
}

// Deployed graphs with a model-time step run on a real-time UTC grid.
void test_receive_pacing()
{
    const auto state = make_temp_state_dir("receive");
    auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
    definition.control = studio_authorization();
    definition.clock.assume_synchronized = true;
    definition.execution.step_rate_hz = 0.1;
    constexpr auto stream = "8a5e7c3b-1d2f-4a6b-9c8d-7e6f5a4b3c2d";
    {
        s7::RuntimeService peer{definition, state};
        peer.initialize_graph();
        const auto id = peer.runtime_instance_uuid();
        auto host = std::make_shared<RecordingHost>();
        s7::ControlPlane sender{s7::ControlNodeDescriptor{.node_uuid = kNodeUuid},
            s7::ControlPlaneOptions{.authorization = studio_authorization(), .deployment_host = host, .clock_sync = assumed_clock}};
        const auto studio = verified_peer("s7_studio.cert.pem");
        const json::object params{{"type","I16"}, {"channels",json::array{"mono"}}, {"frame_rate",json::array{1,1}},
            {"stream_id",stream}, {"max_frames_per_packet",1}, {"window_packets",8}, {"max_wait_ms",250}};
        const json::object diagram{
            {"dt",1.0}, {"document_kind","s7.diagram"},
            {"runtime_nodes",json::array{json::object{{"node_uuid",kNodeUuid},{"endpoint","wss://a"}},
                json::object{{"node_uuid",id},{"endpoint","wss://b"},{"receive_from","rx"}}}},
            {"schema",json::object{{"name","receive"}, {"elements",json::array{
                json::object{{"id","c"},{"type","Constant"},{"node",kNodeUuid},{"params",json::object{{"type","I16"},{"value",1}}}},
                json::object{{"id","tx"},{"type","NetFrameSink"},{"node",kNodeUuid},{"params",params}},
                json::object{{"id","rx"},{"type","NetFrameSource"},{"node",id},{"params",params}}}},
                {"connections",json::array{json::object{{"from_element","c"},{"from_port",0},{"to_element","tx"},{"to_port",0}}}}}}};
        bool legacy = true;
        auto deploy = [&](const json::object& d) {
            return s7::deployment::deploy_diagram(d, [&](const s7::deployment::RuntimeNode& node, const json::object& msg) {
                if (node.node_uuid == kNodeUuid) return Client(sender, studio).send(msg);
                auto reply = s7::parse_json_precise(peer.handle_control_request_json(studio, json::serialize(msg))).as_object();
                if (legacy) reply.erase("frame_receive_pacing");
                return reply;
            }, s7::deployment::DeployOptions{.activation_delay = std::chrono::milliseconds(0)});
        };
        auto result = deploy(diagram);
        expect(!result.committed && !result.errors.empty() && result.errors.front().contains("frame receive pacing"),
               "an older runtime must reject the pacing requirement before prepare");
        legacy = false;
        auto invalid = diagram;
        invalid.at("runtime_nodes").as_array()[1].as_object()["receive_from"] = "tx";
        expect(!deploy(invalid).committed, "a remote sink cannot pace the consumer");
        invalid = diagram;
        invalid.at("schema").as_object().at("elements").as_array()[2].as_object()
            .at("params").as_object()["latency_samples"] = 1;
        const auto errors = s7::deployment::check_network_boundaries(invalid);
        expect(!errors.empty() && errors.front().contains("latency_samples"),
               "offline check must identify a delayed pacing source");
        expect(!deploy(invalid).committed, "startup silence cannot pace a receive-driven node");
        result = deploy(diagram);
        expect(result.committed, "deploy receive-paced graph: " + (result.errors.empty() ? std::string{} : result.errors.front()));
    }
    {
        s7::RuntimeService peer{definition, state};
        peer.initialize_graph();
        std::atomic<bool> stop{false};
        std::ostringstream out, err;
        s7::ServeStats stats;
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        std::jthread serving([&] { stats = peer.serve(stop, limit, out, err); });
        // Wait until the service has opened the pacing stream with no sender.
        while (peer.network_endpoint()->stream_statuses().empty() && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const bool opened = !peer.network_endpoint()->stream_statuses().empty();
        peer.release_graph();
        stop = true;
        serving.join();
        expect(opened && stats.steps == 0 && !out.str().contains("stopped=error"),
               "releasing a waiting graph must discard its stream readiness without stepping the replacement");
    }
    {
        s7::RuntimeService peer{definition, state};
        peer.initialize_graph();
        expect(peer.execution_timing().at("pacing") == "receive", "restore receive pacing from the saved deployment");
        s7::transport::FrameStreamConfig config;
        auto& descriptor = config.descriptor;
        descriptor.stream_id = s7::wire::parse_stream_id(stream);
        descriptor.type = s7::SignalType::I16;
        descriptor.channels = {"mono"};
        descriptor.frame_rate = {1,1};
        descriptor.max_frames_per_packet = 1;
        descriptor.window_packets = descriptor.window_frames = 8;
        const auto endpoint = peer.network_endpoint();
        const auto frames = s7::transport::require_frame_streams(endpoint);
        const auto tx = frames->open_frame_producer(config);
        std::atomic<bool> stop{false};
        std::ostringstream out, err;
        const auto idle = peer.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(10), out, err);
        expect(idle.steps == 0 && peer.step_count() == 0 && !out.str().contains("stopped=error"),
               "a service deadline interrupts the empty receive without consuming or faulting the stream");
        const std::int16_t samples[]{123,456,789};
        expect(frames->publish_frames(tx, samples, 3).frames == 3, "queue three received frames");
        const auto stats = peer.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(650), out, err);
        expect(stats.steps == 3 && peer.step_count() == 3 && out.str().contains("runtime.execution.stopped=error"),
               "consume all available frames before the second clock slot and fault on empty input: " + out.str() + err.str());
        const auto verify_underrun = [&](std::string_view state_name) {
            const auto streams = endpoint->stream_statuses();
            const auto rx = std::ranges::find(streams, s7::transport::StreamRole::Consumer, &s7::transport::StreamStatus::role);
            expect(rx != streams.end() && rx->state == state_name && rx->elements == 3 &&
                   rx->fault == s7::stream::FaultCode::Underrun && rx->recent_faults.size() == 1 &&
                   rx->recent_faults.front().detail == "SINK_UNDERFLOW",
                   "retain the first frame fault and its committed prefix across rollback and close");
        };
        verify_underrun("faulted");
        peer.release_graph();
        verify_underrun("closed");
        endpoint->close_stream(tx);
    }
    std::filesystem::remove_all(state);
}

// One received model-rate frame advances a tick. The output domain decides
// independently how many samples exist at or before that tick's model time.
void test_receive_paced_resampling(unsigned output_hz)
{
    const s7::Rate input_rate{48000, 1}, output_rate{output_hz, 1};
    const auto directory = make_temp_state_dir("receive-resample");
    {
        auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
        s7::RuntimeService node{definition, directory};
        auto stream_config = [](unsigned rate, unsigned packet) {
            s7::transport::FrameStreamConfig config;
            auto& d = config.descriptor;
            d.type = s7::SignalType::F64;
            d.frame_rate = {rate, 1};
            d.max_frames_per_packet = packet;
            d.window_frames = d.window_packets * packet;
            return config;
        };
        const bool equal_rate = output_hz == 48000;
        const auto input = stream_config(48000, equal_rate ? 256 : 5);
        const auto output = stream_config(output_hz, equal_rate ? 256 : 3);
        auto params = [](const s7::transport::FrameStreamConfig& config) {
            const auto& d = config.descriptor;
            return json::object{{"stream_id", s7::wire::to_string(d.stream_id)}, {"type", "F64"},
                {"channels", json::array{"mono"}}, {"frame_rate", json::array{d.frame_rate.numerator, 1}},
                {"max_frames_per_packet", d.max_frames_per_packet}, {"window_packets", d.window_packets}, {"max_wait_ms", 1000},
                {"max_batch_latency_ms", 100}};
        };
        s7::NodePart part;
        part.model_time_rate = input_rate;
        part.receive_from = "rx";
        part.schema = {{"name", "receive-resample"}, {"elements", json::array{
            json::object{{"id","rx"},{"type","NetFrameSource"},{"params",params(input)}},
            json::object{{"id","convert"},{"type","Resampler"},{"params",json::object{{"order",1},{"output_rate_hz",output_hz}}}},
            json::object{{"id","tx"},{"type","NetFrameSink"},{"params",params(output)}}}},
            {"connections",json::array{
                json::object{{"from_element","rx"},{"from_port",0},{"to_element","convert"},{"to_port",0}},
                json::object{{"from_element","convert"},{"from_port",0},{"to_element","tx"},{"to_port",0}}}}};
        node.deploy(part);
        const auto endpoint = node.network_endpoint();
        const auto frames = s7::transport::require_frame_streams(endpoint);
        const auto sender = frames->open_frame_producer(input);
        const auto receiver = frames->open_frame_consumer(output);
        std::vector<double> samples(equal_rate ? 256 : 17);
        for (std::size_t i = 0; i < samples.size(); ++i) samples[i] = static_cast<double>((7 * i + 1) % 11);
        expect(frames->publish_frames(sender, samples.data(), samples.size()).frames == samples.size(), "queue resampler input");
        std::atomic<bool> stop{false};
        std::ostringstream out, err;
        const auto stats = node.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(100), out, err);
        expect(stats.steps == samples.size() && !out.str().contains("stopped=error"), "advance exactly the input ticks: " + err.str() + out.str());

        s7::Resampler reference(1);
        double value{};
        const s7::InputBinding binding = &value;
        reference.bind_inputs(std::span(&binding, 1));
        reference.adopt_rate(output_rate);
        reference.adopt_input_rate(input_rate);
        const auto expected = s7::resampling::samples_through(samples.size() - 1, output_rate, input_rate);
        const auto statuses = endpoint->stream_statuses();
        const auto it = std::ranges::find_if(statuses, [&](const auto& st) {
            return st.stream_id == output.descriptor.stream_id && st.role == s7::transport::StreamRole::Producer;
        });
        expect(it != statuses.end() && it->elements == expected, "publish exactly the samples due in the output domain");
        if (equal_rate) expect(it->packets == 1, "one admitted 256-frame packet must fit one equal-rate output packet");
        std::size_t taken = 0;
        for (std::uint64_t j = 0; j < expected; ++j) {
            const auto need = s7::resampling::samples_through(j, input_rate, output_rate);
            while (taken < need) { value = samples.at(taken++); reference.capture_input(); }
            reference.step();
            double actual{};
            expect(frames->receive_frames(receiver, &actual, 1).frames == 1 &&
                   actual == *static_cast<const double*>(reference.outputs()[0]), "transport batching changed resampler output");
        }
    }
    std::filesystem::remove_all(directory);
}

void test_grid_pacing()
{
    auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
    definition.control = studio_authorization();
    definition.clock.assume_synchronized = true;
    const auto state_dir = make_temp_state_dir("grid");
    {
        s7::RuntimeService service{definition, state_dir};
        service.initialize_graph();
        const auto node = service.runtime_instance_uuid();
        const auto studio = verified_peer("s7_studio.cert.pem");
        auto deploy = [&](const json::array& elements, const json::array& connections) {
            const json::object diagram{
                {"document_kind", "s7.diagram"},
                {"runtime_nodes", json::array{json::object{{"node_uuid", node}, {"endpoint", "in-process"}}}},
                {"schema", json::object{{"name", "grid"}, {"elements", elements}, {"connections", connections}}},
                {"dt", 0.01},
            };
            const auto result = s7::deployment::deploy_diagram(
                diagram,
                [&](const s7::deployment::RuntimeNode&, const json::object& message) {
                    return s7::parse_json_precise(service.handle_control_request_json(studio, json::serialize(message))).as_object();
                },
                s7::deployment::DeployOptions{.activation_delay = std::chrono::milliseconds(0)});
            expect(result.committed, "deployed: " + (result.errors.empty() ? std::string() : result.errors.front()));
        };
        auto timing = [&] {
            return s7::parse_json_precise(service.handle_control_request_json(
                       ControlPeer{}, R"({"type":"LIST_DEPLOYMENTS","request_id":"l","protocol_version":1})"))
                .as_object()
                .at("timing")
                .as_object();
        };
        std::atomic<bool> stop{false};
        std::ostringstream out;
        std::ostringstream err;

        deploy(json::array{json::object{{"id", "c"}, {"type", "Constant"}, {"params", json::object{{"value", 3.0}}}, {"node", node}}},
               json::array{});
        const auto pacing = service.pacing();
        expect(pacing.period_ns == 10'000'000, "a 10 ms grid from dt");
        expect(timing().at("pacing").as_string() == "grid", "reported as a grid");

        // Serving starts 300 ms after activation: the missed steps are caught up, not dropped.
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto stats = service.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(200), out, err);
        const auto expected = (s7::clock::utc_now_ns() - pacing.origin_utc_ns) / 10'000'000;
        expect(stats.steps >= 40 && service.step_count() >= 40, "caught up: " + std::to_string(stats.steps) + " steps");
        expect(std::llabs(static_cast<long long>(service.step_count()) - expected) <= 3,
               "step n runs at origin + n * dt: " + std::to_string(service.step_count()) + " steps, " + std::to_string(expected) + " slots");
        expect(timing().at("max_lag_ns").to_number<std::int64_t>() >= 250'000'000, "the initial lag is reported");
        expect(timing().at("lag_ns").to_number<std::int64_t>() < 50'000'000, "and then it keeps time");

        const auto resumed = service.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(80), out, err);
        expect(resumed.steps > 0 && resumed.steps < 30, "serving again continues the grid without replaying completed slots");

        // A scheduled activation: the current graph runs until the moment, then the new one starts its grid there.
        {
            std::atomic<bool> stop_serving{false};
            std::thread serving([&] { static_cast<void>(service.serve(stop_serving, std::nullopt, out, err)); });
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            const json::object scheduled_diagram{
                {"document_kind", "s7.diagram"},
                {"runtime_nodes", json::array{json::object{{"node_uuid", node}, {"endpoint", "in-process"}}}},
                {"schema", json::object{{"name", "grid"},
                                        {"elements", json::array{json::object{{"id", "c"}, {"type", "Constant"},
                                                                              {"params", json::object{{"value", 4.0}}}, {"node", node}}}}}},
                {"dt", 0.01},
            };
            const auto result = s7::deployment::deploy_diagram(
                scheduled_diagram,
                [&](const s7::deployment::RuntimeNode&, const json::object& message) {
                    return s7::parse_json_precise(service.handle_control_request_json(studio, json::serialize(message))).as_object();
                },
                s7::deployment::DeployOptions{.activation_delay = std::chrono::milliseconds(300)});
            expect(result.committed && result.activate_at_ns, "committed with an activation time");
            std::int64_t last_old = 0;
            std::int64_t first_new = 0;
            while (first_new == 0 && s7::clock::utc_now_ns() < *result.activate_at_ns + 1'000'000'000) {
                // The old value is stamped before reading it, the new one after: the
                // stamps bound when the switch happened.
                const auto before = s7::clock::utc_now_ns();
                const auto value = service.active_real_output("c");
                (value == 3.0 ? last_old : first_new) = value == 3.0 ? before : s7::clock::utc_now_ns();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            stop_serving = true;
            serving.join();
            // The switch lands at the activation time, within scheduling jitter.
            expect(last_old > *result.activate_at_ns - 100'000'000 && last_old < first_new,
                   "the old graph ran until the activation time (last old " + std::to_string(last_old - *result.activate_at_ns) +
                       " ns, first new " + std::to_string(first_new - *result.activate_at_ns) + " ns from it)");
            expect(first_new >= *result.activate_at_ns && first_new < *result.activate_at_ns + 100'000'000, "the new graph started at it");
            expect(service.pacing().origin_utc_ns == *result.activate_at_ns, "its grid starts at the activation time");
        }

        // A graph that faults stops; after recovery the grid skips the slots it missed.
        deploy(json::array{json::object{{"id", "in"}, {"type", "NetSource"},
                                        {"params", json::object{{"stream_id", "6e5d4c3b-2a1f-4e0d-9c8b-7a6f5e4d3c2b"}, {"type", "F64"}, {"max_wait_ms", 20}}},
                                        {"node", node}},
                           json::object{{"id", "g"}, {"type", "Gain"}, {"params", json::object{{"factor", 2.0}}}, {"node", node}}},
               json::array{json::object{{"from_element", "in"}, {"from_port", 0}, {"to_element", "g"}, {"to_port", 0}}});
        std::thread serving([&] { static_cast<void>(service.serve(stop, std::nullopt, out, err)); });
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        static_cast<void>(service.handle_control_request_json(
            studio, R"({"type":"RECOVER_STREAM","request_id":"r","protocol_version":1,"stream_id":"6e5d4c3b-2a1f-4e0d-9c8b-7a6f5e4d3c2b"})"));
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        stop = true;
        serving.join();
        expect(out.str().find("runtime.execution.stopped=error") != std::string::npos, "the fault stopped stepping");
        expect(out.str().find("runtime.execution.grid_rebased skipped_steps=") != std::string::npos, "the grid moved on: " + out.str());
        expect(timing().at("rebases").to_number<std::int64_t>() >= 1 && service.step_count() < 5,
               "no burst of missed steps: " + std::to_string(service.step_count()));
    }
    std::filesystem::remove_all(state_dir);
}

void test_array_schema_declaration()
{
    const auto schema = boost::json::parse(R"({
        "name":"array_metadata", "dt":0.01, "elements":[], "connections":[],
        "exposed_outputs":[{"name":"field","type":"F64","element":"future","shape":[4,5]}]
    })");
    const auto definition = s7::JsonSchemaLoader::load_from_json(schema);
    const auto& port = definition.exposed_outputs.at(0);
    expect(port.array && port.array->rank() == 2 && port.array->element_count() == 20,
           "headless schema preserves the declared array shape");
}

// A step that waits for stream data (up to max_wait) holds the graph; the
// control plane must still answer, since an operator inspects exactly then.
void test_control_answers_while_a_step_waits()
{
    auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(1.0));
    definition.control = studio_authorization();
    definition.clock.assume_synchronized = true;
    const auto state_dir = make_temp_state_dir("waiting");
    {
        s7::RuntimeService service{definition, state_dir};
        service.initialize_graph();
        const auto node = service.runtime_instance_uuid();
        const auto studio = verified_peer("s7_studio.cert.pem");
        auto deploy = [&](const json::array& elements, const std::chrono::milliseconds delay) {
            const json::object diagram{
                {"document_kind", "s7.diagram"},
                {"runtime_nodes", json::array{json::object{{"node_uuid", node}, {"endpoint", "in-process"}}}},
                {"schema", json::object{{"name", "waiting"}, {"elements", elements}, {"connections", json::array{}}}},
                {"dt", 0.01},
            };
            return s7::deployment::deploy_diagram(
                diagram,
                [&](const s7::deployment::RuntimeNode&, const json::object& message) {
                    return s7::parse_json_precise(service.handle_control_request_json(studio, json::serialize(message))).as_object();
                },
                s7::deployment::DeployOptions{.activation_delay = delay});
        };
        // No producer: the first step waits 1.5 s for data, then the stream underruns.
        const auto first = deploy(json::array{json::object{
                                      {"id", "in"}, {"type", "NetSource"}, {"node", node},
                                      {"params", json::object{{"stream_id", "7f6e5d4c-3b2a-4f1e-8d9c-8b7a6f5e4d3c"},
                                                              {"type", "F64"}, {"max_wait_ms", 1500}}}}},
                                  std::chrono::milliseconds(0));
        expect(first.committed, "deployed the waiting graph");
        std::atomic<bool> stop{false};
        std::ostringstream out;
        std::ostringstream err;
        std::thread serving([&] { static_cast<void>(service.serve(stop, std::nullopt, out, err)); });
        std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the step is now waiting

        auto timed = [&](const ControlPeer& peer, const std::string& request) {
            const auto started = std::chrono::steady_clock::now();
            auto response = s7::parse_json_precise(service.handle_control_request_json(peer, request)).as_object();
            return std::pair{std::chrono::steady_clock::now() - started, std::move(response)};
        };
        const auto [info_time, info] = timed(ControlPeer{}, R"({"type":"GET_NODE_INFO","request_id":"i","protocol_version":1})");
        const auto [status_time, status] = timed(ControlPeer{}, R"({"type":"GET_STREAM_STATUS","request_id":"s","protocol_version":1})");
        const auto [list_time, list] = timed(ControlPeer{}, R"({"type":"LIST_DEPLOYMENTS","request_id":"l","protocol_version":1})");
        const auto still_waiting = status.at("streams").as_array().at(0).as_object().at("state").as_string() != "faulted";
        // A scheduled deployment commits without waiting for the step either.
        const auto started = std::chrono::steady_clock::now();
        const auto second = deploy(json::array{json::object{{"id", "c"}, {"type", "Constant"}, {"node", node},
                                                            {"params", json::object{{"value", 5.0}}}}},
                                   std::chrono::milliseconds(2000));
        const auto deploy_time = std::chrono::steady_clock::now() - started;
        stop = true;
        serving.join();

        const auto limit = std::chrono::milliseconds(500);
        const auto ms = [](auto d) { return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(d).count()); };
        expect(info.at("type").as_string() == "NODE_INFO" && info_time < limit, "NODE_INFO answered in " + ms(info_time) + " ms");
        expect(still_waiting, "the requests were answered while the step still waited");
        expect(status.at("type").as_string() == "STREAM_STATUS" && status_time < limit,
               "STREAM_STATUS answered in " + ms(status_time) + " ms");
        expect(list.contains("timing") && list_time < limit, "LIST_DEPLOYMENTS answered in " + ms(list_time) + " ms");
        expect(second.committed && second.activate_at_ns, "scheduled the next graph");
        expect(deploy_time < std::chrono::milliseconds(800), "the scheduled deployment committed in " + ms(deploy_time) + " ms");
    }
    std::filesystem::remove_all(state_dir);
}

// A stand-in for the hardware plugin's live run: steps its own graph, as the
// device would, and records which threads prepared and destroyed it.
class FakeLiveRun final : public s7::hardware::LiveRun {
public:
    FakeLiveRun(s7::ExecutableGraph& graph, const s7::Rate rate) : runtime_(std::move(graph)) { runtime_.set_model_time_rate(rate); }
    ~FakeLiveRun() override { destroyed_on = std::this_thread::get_id(); }
    s7::NodeRuntime& runtime() noexcept override { return runtime_; }
    std::string prepare(bool) override
    {
        prepared_on = std::this_thread::get_id();
        return "fake device";
    }
    void execute(const std::uint64_t frames, const std::stop_token stop, const s7::hardware::Run::StepObserver& observe) override
    {
        for (std::uint64_t n = 0; n < frames && !stop.stop_requested(); ++n) {
            runtime_.step();
            if (after_step) after_step();
            observe(n + 1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    static inline std::thread::id prepared_on{};
    static inline std::thread::id destroyed_on{};
    static inline std::function<void()> after_step{};

private:
    s7::NodeRuntime runtime_;
};

s7::hardware::LiveRun* fake_live_run(s7::ExecutableGraph& graph, const s7::Rate rate,
                                    std::span<const std::filesystem::path>)
{
    // Like the plugin: nothing for a graph without "hardware" (here: an element named device).
    return graph.elements.contains("device") ? new FakeLiveRun(graph, rate) : nullptr;
}

// The node core called directly (ADR-030), as Studio's embedded node uses it.
void test_node_core_api()
{
    const auto state_dir = make_temp_state_dir("core");
    {
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(json::parse(R"({"name":"embedded","elements":[],"connections":[]})")),
                                state_dir};
        s7::NodePart part;
        part.schema = constant_gain_fragment(2.0);
        part.schema["elements"].as_array()[1].as_object()["params"].as_object()["factor"] = 3.0;
        part.schema.erase("dt");
        part.model_time_rate = s7::Rate{100, 1};
        node.deploy(part);

        // Step limit and the observation hook, after every committed step.
        std::vector<double> seen;
        auto result = node.run({.max_steps = 5, .committed = [&](const s7::NodeRuntime& graph, std::uint64_t steps) {
                                    expect(steps == seen.size() + 1, "committed steps are counted");
                                    seen.push_back(graph.real_output_of("gain"));
                                }},
                               {});
        expect(result.steps == 5 && !result.device_paced && seen == std::vector<double>(5, 6.0) && node.step_count() == 5,
               "five unpaced steps, each observed");
        // `proceed` may pause; false ends the run. A stop ends it too.
        int asked = 0;
        result = node.run({.proceed = [&] { return ++asked < 3; }}, {});
        expect(result.steps == 2 && asked == 3, "proceed ends the run");
        std::stop_source stopped;
        stopped.request_stop();
        expect(node.run({}, stopped.get_token()).steps == 0, "a stopped run takes no step");
        double observed = 0;
        node.with_graph([&](const s7::NodeRuntime& graph) { observed = graph.real_output_of("source"); });
        expect(observed == 2.0, "the active graph is accessible for observation setup");

        // A deployment may activate while proceed is waiting outside the graph lock.
        auto replacement = part;
        replacement.schema["elements"].as_array()[0].as_object()["params"].as_object()["value"] = 4.0;
        int boundaries = 0;
        seen.clear();
        result = node.run({.max_steps = 2,
                           .proceed = [&] {
                               if (++boundaries == 2) node.deploy(replacement);
                               return true;
                           },
                           .committed = [&](const s7::NodeRuntime& graph, std::uint64_t) {
                               seen.push_back(graph.real_output_of("gain"));
                           }}, {});
        expect(result.steps == 1 && seen == std::vector<double>{6.0} && node.step_count() == 0,
               "a run ends at graph replacement without stepping the new graph");
        expect(node.run({.max_steps = 1}, {}).steps == 1 && node.active_real_output("gain") == 12.0,
               "the next run starts with the replacement graph");

        // A failing step ends the run with its error.
        s7::NodePart waiting;
        waiting.schema = json::parse(R"({"name":"wait","elements":[{"id":"in","type":"NetSource","params":{"stream_id":"1b2c3d4e-5f60-4a7b-8c9d-0e1f2a3b4c5d","type":"F64","max_wait_ms":10}}],"connections":[]})").as_object();
        waiting.model_time_rate = s7::Rate{100, 1};
        node.deploy(waiting);
        bool failed = false;
        try {
            static_cast<void>(node.run({.max_steps = 3}, {}));
        } catch (const std::exception& ex) {
            failed = std::string(ex.what()).find("UNDERRUN") != std::string::npos;
        }
        expect(failed, "a failing step ends the run with its error");

        // A graph the hardware plugin takes is paced by its device, on this thread.
        node.set_live_run_factory(&fake_live_run);
        s7::NodePart device = part;
        device.schema["elements"].as_array()[0].as_object()["id"] = "device";
        device.schema["connections"].as_array()[0].as_object()["from_element"] = "device";
        node.deploy(device);
        seen.clear();
        result = node.run({.max_steps = 4, .committed = [&](const s7::NodeRuntime& graph, std::uint64_t) {
                               seen.push_back(graph.real_output_of("gain"));
                           }},
                          {});
        expect(result.device_paced && result.steps == 4 && seen.size() == 4, "a device-paced run, observed at each step");
        node.deploy(device);
        result = node.run({.max_steps = 4, .log = [&](const std::string&) { node.deploy(replacement); }}, {});
        expect(result.device_paced && result.steps == 0 && node.step_count() == 0,
               "replacement during device preparation leaves the new graph at its first step");
        node.release_graph();
        expect(FakeLiveRun::prepared_on == std::this_thread::get_id() && FakeLiveRun::destroyed_on == std::this_thread::get_id(),
               "the device run is prepared, executed and destroyed on the running thread");
    }
    {
        // A headless node serves a device-paced graph too.
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(json::parse(R"({"name":"headless","elements":[],"connections":[]})")),
                                state_dir};
        node.set_live_run_factory(&fake_live_run);
        s7::NodePart device;
        device.schema = json::parse(R"({"name":"dev","elements":[{"id":"device","type":"Constant","params":{"value":1}}],"connections":[]})").as_object();
        device.model_time_rate = s7::Rate{100, 1};
        device.model_time_step_ns = 10'000'000;
        node.deploy(device);
        expect(node.execution_timing().at("pacing") == "device", "report device pacing on a deployed graph with dt");
        std::atomic<bool> stop{false};
        std::ostringstream out;
        std::ostringstream err;
        const auto stats = node.serve(stop, std::chrono::steady_clock::now() + std::chrono::milliseconds(300), out, err);
        expect(out.str().find("runtime.execution=device fake device") != std::string::npos && stats.steps > 10 && node.step_count() > 10,
               "the serving node runs the graph paced by its device: " + out.str() + err.str());
        expect(FakeLiveRun::prepared_on == std::this_thread::get_id(), "prepared and executed by the serving thread");
    }
    {
        // A node without the hardware plugin still runs graphs without hardware.
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(json::parse(R"({"name":"plain","elements":[],"connections":[]})")),
                                state_dir};
        s7::NodePart part;
        part.schema = constant_gain_fragment(1.0);
        part.model_time_rate = s7::Rate{100, 1};
        node.deploy(part);
        expect(node.run({.max_steps = 1}, {}).steps == 1, "a plain node runs a graph without hardware");
    }
    std::filesystem::remove_all(state_dir);
}

void test_multirate_startup()
{
    const auto state_dir = make_temp_state_dir("multirate-startup");
    const auto graph = json::parse(R"({
        "name":"multirate-startup","dt":0.02,"execution":{"step_rate_hz":80},
        "elements":[{"id":"source","type":"Constant","params":{"value":1.0}},
                    {"id":"convert","type":"Resampler","params":{"output_rate_hz":25}},
                    {"id":"output","type":"Gain","params":{"factor":1.0}}],
        "connections":[{"from_element":"source","from_port":0,"to_element":"convert","to_port":0},
                       {"from_element":"convert","from_port":0,"to_element":"output","to_port":0}]
    })").as_object();
    {
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(graph), state_dir};
        node.initialize_graph();
        expect(node.pacing().rate == s7::Rate{50, 1} && !node.pacing().period_ns,
               "startup uses its model rate independently of the serving clock");
        expect(node.run({.max_steps = 3}, {}).steps == 3, "startup graph schedules both rate domains");
        node.with_graph([](const s7::NodeRuntime& runtime) {
            expect(runtime.model_time_ns() == 60'000'000, "three steps use the model dt");
        });
    }
    {
        auto fallback = graph;
        fallback.erase("dt");
        fallback.at("execution").as_object()["step_rate_hz"] = 50;
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(fallback), state_dir};
        node.initialize_graph();
        expect(node.run({.max_steps = 3}, {}).steps == 3, "startup can use the configured execution rate as its model rate");
    }
    {
        auto simulation = graph;
        simulation["simulation"] = json::object{{"periods", 1}, {"frequency_hz", 1}, {"sample_rate_hz", 100}};
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(simulation), state_dir};
        node.initialize_graph();
        const auto count = node.simulation_step_count();
        const auto ran = node.run_startup_simulation({});
        expect(count == 50 && ran && ran->steps == count,
               "the simulation budget uses the model rate chosen for the graph");
        node.with_graph([](const auto& runtime) {
            expect(runtime.model_time_ns() == 1'000'000'000, "one period at 1 Hz takes one model second");
        });
    }
    std::filesystem::remove_all(state_dir);
}

void test_served_device_replacement()
{
    const auto state_dir = make_temp_state_dir("served-device-replacement");
    {
        s7::RuntimeService node{s7::JsonSchemaLoader::load_from_json(json::parse(R"({"name":"headless","elements":[]})")),
                                state_dir};
        node.set_live_run_factory(&fake_live_run);
        const auto device = json::parse(R"({"name":"device","elements":[{"id":"device","type":"Constant","params":{"value":1}}]})");
        node.deploy({.schema = device.as_object(), .model_time_rate = s7::Rate{100, 1}});
        std::binary_semaphore step_ready{0};
        std::binary_semaphore publish_step{0};
        bool first = true;
        FakeLiveRun::after_step = [&] {
            if (!std::exchange(first, false)) return;
            step_ready.release();
            static_cast<void>(publish_step.try_acquire_for(std::chrono::seconds(5)));
        };
        std::atomic<bool> stop{false};
        std::ostringstream out;
        std::ostringstream err;
        std::jthread worker([&] {
            static_cast<void>(node.serve(stop, std::chrono::steady_clock::now() + std::chrono::seconds(5), out, err));
        });
        const auto ready = step_ready.try_acquire_for(std::chrono::seconds(3));
        if (ready) node.deploy({.schema = constant_gain_fragment(2.0), .model_time_rate = s7::Rate{100, 1}});
        stop = true;
        publish_step.release();
        worker.join();
        FakeLiveRun::after_step = {};
        expect(ready && node.step_count() == 0, "the retired device cannot publish steps for the replacement");
        node.with_graph([](const auto& runtime) {
            expect(runtime.step_count() == 0, "the replacement graph still has its initial state");
        });
    }
    std::filesystem::remove_all(state_dir);
}

void test_failed_transport_setup_keeps_active_graph()
{
    const auto state_dir = make_temp_state_dir("failed-transport-setup");
    {
        auto definition = s7::JsonSchemaLoader::load_from_json(constant_gain_fragment(2.0));
        definition.server.enabled = true;
        s7::RuntimeService service{definition, state_dir};
        service.initialize_graph();
        service.step();
        auto replacement = s7::NodePart{.schema = constant_gain_fragment(3.0),
                                       .data_peers = {{"wss://127.0.0.1:1", kNodeUuid, false}}};
        bool rejected = false;
        try {
            service.deploy(replacement);
        } catch (const std::invalid_argument& ex) {
            rejected = std::string_view(ex.what()).find("TLS client requires") != std::string_view::npos;
        }
        expect(rejected && service.step_count() == 1 && service.active_real_output("gain") == 2.0,
               "a data peer setup failure preserves the running graph and its committed steps");
    }
    std::filesystem::remove_all(state_dir);
}

// Several nodes in one process (Studio's documents, each with its embedded
// node): each graph's network boundaries use its own node's endpoint, never
// another node's, whatever the order of construction, deployment and runs.
void test_nodes_share_a_process()
{
    const auto first_dir = make_temp_state_dir("shared-a");
    const auto second_dir = make_temp_state_dir("shared-b");
    {
        const auto empty = R"({"name":"node","elements":[],"connections":[]})";
        s7::RuntimeService first{s7::JsonSchemaLoader::load_from_json(json::parse(empty)), first_dir};
        s7::RuntimeService second{s7::JsonSchemaLoader::load_from_json(json::parse(empty)), second_dir};
        const auto sink = [](const char* stream) {
            s7::NodePart part;
            part.schema = json::parse(std::string(R"({"name":"sink","elements":[{"id":"c","type":"Constant","params":{"value":1}},
                {"id":"s","type":"NetSink","params":{"type":"F64","stream_id":")") + stream + R"("}}],
                "connections":[{"from_element":"c","from_port":0,"to_element":"s","to_port":0}]})").as_object();
            part.model_time_rate = s7::Rate{100, 1};
            return part;
        };
        constexpr auto first_stream = "2a3b4c5d-6e7f-4a8b-9c0d-1e2f3a4b5c6d", second_stream = "3b4c5d6e-7f80-4a9b-8c1d-2e3f4a5b6c7d";
        first.deploy(sink(first_stream));
        second.deploy(sink(second_stream));
        expect(first.run({.max_steps = 3}, {}).steps == 3 && second.run({.max_steps = 3}, {}).steps == 3, "both nodes run");
        const auto streams = [](const s7::RuntimeService& node) {
            std::vector<std::string> ids;
            for (const auto& status : node.network_endpoint()->stream_statuses()) ids.push_back(s7::wire::to_string(status.stream_id));
            return ids;
        };
        expect(streams(first) == std::vector<std::string>{first_stream}, "the first node's sink is on its own endpoint");
        expect(streams(second) == std::vector<std::string>{second_stream}, "the second node's sink is on its own endpoint");
    }
    std::filesystem::remove_all(first_dir);
    std::filesystem::remove_all(second_dir);
}

int main(int argc, char** argv)
try {
    if (argc == 2 && std::string_view(argv[1]) == "--array-schema") {
        test_array_schema_declaration();
        return 0;
    }
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    test_canonical_json();
    test_authorization();
    test_deployment_lifecycle();
    test_prepare_expiry();
    test_stream_status_and_recovery();
    s7::register_net_elements(s7::ElementRegistry::instance());
    test_deploy_client();
    test_deployment_survives_restart();
    test_base64url();
    test_chunked_transfer();
    test_oversized_configuration_read_back();
    test_runtime_deployment_over_mtls();
    test_plaintext_data_requires_policy();
    test_large_deployment_over_mtls();
    test_clock_loss();
    test_receive_pacing();
    test_receive_paced_resampling(16000);
    test_receive_paced_resampling(44100);
    test_receive_paced_resampling(48000);
    test_multirate_startup();
    test_receive_paced_resampling(96000);
    test_grid_pacing();
    test_control_answers_while_a_step_waits();
    test_concurrent_prepare();
    test_shutdown_drains_control();
    test_run_boundaries();
    test_node_core_api();
    test_served_device_replacement();
    test_failed_transport_setup_keeps_active_graph();
    test_nodes_share_a_process();
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "s7runtime deployment smoke: " << ex.what() << '\n';
    return 1;
}
