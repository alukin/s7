// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7RUNTIME_INCLUDE_S7_CONTROL_PLANE_HPP
#define S7RUNTIME_INCLUDE_S7_CONTROL_PLANE_HPP

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <boost/json.hpp>

#include "s7/clock_sync.hpp"
#include "s7/rate.hpp"
#include "s7/transport.hpp"

namespace s7 {

struct ControlLibraryInfo {
    std::string library_id;
    std::string kind{"builtin"};
    std::string version{"0.0.0"};
    std::string target_triple;
    std::string origin{"builtin"};
    std::string status{"ready"};
    std::string status_reason;
    std::vector<std::string> elements;
};

struct ControlNodeDescriptor {
    std::string node_uuid;
    std::string node_name;
    std::string display_name;
    std::string runtime_version{S7_PROJECT_VERSION};
    std::uint64_t protocol_version{1};
    std::string instance_id;
    std::string started_at;
    std::string identity_certificate_file;
    std::string identity_certificate_common_name;
    std::string identity_certificate_fingerprint_sha256;
    std::string listen_url;
    std::string os_family;
    std::string os_version;
    std::string architecture;
    std::string target_triple;
    std::vector<ControlLibraryInfo> libraries;
    std::vector<std::string> element_types;
    std::vector<std::string> hardware_capabilities;
};

// The single Studio allowed to change this node's configuration: its client
// certificate must carry the control-node key purpose (Extended Key Usage)
// and match the pinned fingerprint. Unconfigured means no peer may change configuration.
struct ControlAuthorization {
    std::string studio_key_purpose_oid;
    std::string studio_certificate_sha256;

    [[nodiscard]] auto configured() const -> bool
    {
        return !studio_key_purpose_oid.empty() && !studio_certificate_sha256.empty();
    }
};

// A node's assigned graph, validated and compiled by PREPARE_DEPLOYMENT but not
// yet running.
class StagedConfiguration {
public:
    virtual ~StagedConfiguration() = default;
};

// This node's part of a deployed diagram.
struct NodePart {
    boost::json::object schema;                  // deployment::extract_node_schema
    std::vector<transport::DataPeer> data_peers; // the nodes producing the streams it consumes
    std::optional<std::int64_t> model_time_step_ns; // the diagram's `dt` rounded to ns: paces real time only
    std::string data_endpoint{};
    std::string data_security{};
    std::optional<Rate> model_time_rate{}; // the same `dt` as an exact rate: the node's model-time base
    bool paired_boundaries{}; // the node takes part in an explicit boundary pair: needs the causal schedule
    std::string receive_from{}; // a paired NetFrameSource selected as the pacing input
};

struct DeploymentActivation {
    std::optional<std::int64_t> at_utc_ns;
    // Restoring a deployment starts on a later slot of its original grid.
    std::optional<std::int64_t> grid_origin_utc_ns{};
};

// Runs deployed configurations on behalf of the control plane.
class DeploymentHost {
public:
    virtual ~DeploymentHost() = default;

    // Validates and compiles this node's part of the deployed diagram without
    // activating it. Throws std::exception describing why the configuration
    // is invalid.
    [[nodiscard]] virtual auto stage(const NodePart& part) -> std::unique_ptr<StagedConfiguration> = 0;

    // Makes the staged configuration the running graph: now, or at
    // activation.at_utc_ns, until which the previous graph keeps running. With
    // a model-time step the grid starts there unless an existing origin is supplied.
    // On failure throws and leaves the previously active graph running.
    virtual void activate(StagedConfiguration& staged, DeploymentActivation activation) = 0;

    // Whether the active graph is being stepped: "stepping" or "not_stepping".
    [[nodiscard]] virtual auto execution_state() const -> std::string = 0;
    // How the active graph is paced (NODE_INFO.state.timing, DEPLOYMENTS.timing).
    [[nodiscard]] virtual auto execution_timing() const -> boost::json::object { return {}; }
};

struct ControlPlaneOptions {
    std::filesystem::path storage_dir; // peers.json, deployment.json; empty: not persisted
    ControlAuthorization authorization;
    std::shared_ptr<DeploymentHost> deployment_host; // null: deployments are refused
    std::function<void(const std::string&)> log;     // authorization decisions
    std::chrono::seconds prepare_ttl{std::chrono::minutes(5)};
    transport::RuntimeNetEndpointPtr network; // streams for GET_STREAM_STATUS / RECOVER_STREAM
    std::function<void()> on_stream_recovered; // after a successful RECOVER_STREAM
    // Configuration size limits (S7_Control_Protocol_MVP.md section 5.6),
    // advertised in NODE_INFO.control_limits: PREPARE_DEPLOYMENT carries a
    // configuration of up to max_configuration_bytes; a larger one arrives by
    // chunked transfer, in chunks of up to max_chunk_bytes (at most 1 MiB),
    // up to max_transfer_bytes in all (at most 256 MiB).
    std::size_t max_configuration_bytes{1024 * 1024};
    std::size_t max_chunk_bytes{1024 * 1024};
    std::size_t max_transfer_bytes{64 * 1024 * 1024};
    // The node's clock synchronization (default: the kernel's NTP state) and
    // the error bound within which its UTC times count as the shared "utc"
    // clock domain (NODE_INFO.clock_sync, clock_domains).
    std::function<clock::SyncStatus()> clock_sync;
    std::int64_t max_clock_error_ns{250'000'000};
    // Actual bound/advertised listener addresses, including ephemeral ports.
    std::function<boost::json::object()> network_info;
    std::size_t max_peers{256}; // configured seeds plus unverified discovery hints (at most 1024)
    std::chrono::seconds peer_hint_ttl{std::chrono::hours(24)};
    std::function<std::chrono::system_clock::time_point()> peer_clock = std::chrono::system_clock::now;
    // Execution state of the active graph, reported as STREAM_STATUS.execution
    // when set (e.g. whether a retried step may be inexact, ADR-029).
    std::function<boost::json::object()> execution_status;
};

class ControlPlane {
public:
    explicit ControlPlane(ControlNodeDescriptor descriptor, ControlPlaneOptions options = {});

    [[nodiscard]] const ControlNodeDescriptor& descriptor() const noexcept { return descriptor_; }
    void add_seed_peer(const std::string& endpoint);

    // The active deployment survives restarts: a commit writes it to
    // storage_dir/deployment.json, and restore_deployment() stages and
    // activates it again at startup, with its revision, so the next
    // deployment builds on it. A record that cannot be restored (corrupt,
    // or the node can no longer run it) is logged and reported in the
    // deployment history as "restore_failed"; the node then starts idle.
    enum class RestoreOutcome : std::uint8_t { NothingPersisted, Restored, Failed };
    auto restore_deployment() -> RestoreOutcome;
    [[nodiscard]] auto handle_request_json(const transport::ControlPeer& peer, const std::string& request_json)
        -> std::string;

private:
    struct PeerEntry {
        std::string endpoint;
        bool configured_seed{};
        std::string expires_at;
        std::optional<std::string> node_uuid;
        std::optional<std::string> node_name;
        std::optional<std::string> identity_certificate_common_name;
        std::optional<std::string> identity_certificate_fingerprint_sha256;
        std::string trust_state{"unverified"};
        std::string reachability{"offline"};
        std::optional<std::string> last_seen_at;
        std::optional<std::string> last_failure_at;
        std::optional<std::string> os_family;
        std::optional<std::string> architecture;
    };

    struct PreparedDeployment {
        std::string deployment_id;
        std::uint64_t revision{};
        std::uint64_t base_revision{};
        std::string project_revision;
        std::string configuration_digest;
        std::string prepare_token;
        std::string prepared_at;
        std::string expires_at;
        std::chrono::steady_clock::time_point expires;
        std::shared_ptr<StagedConfiguration> staged;
        boost::json::object configuration; // as received (diagram, project_revision, configuration_digest)
        boost::json::object diagram;       // as deployed
        boost::json::object node_schema;   // this node's part of it
    };

    struct ActiveDeployment {
        std::string deployment_id;
        std::uint64_t revision{};
        std::string project_revision;
        std::string configuration_digest;
        std::string committed_at;
        std::string prepare_token; // makes a repeated commit idempotent (empty after a restore)
        boost::json::object configuration;
        boost::json::object diagram;
        boost::json::object node_schema;
        bool restored{false}; // restored at startup from deployment.json
        std::optional<std::int64_t> activate_at_ns; // UTC; the graph runs from then
    };

    // A configuration arriving in chunks (BEGIN / CHUNK / END_CONFIGURATION_TRANSFER).
    struct ConfigurationTransfer {
        std::uint64_t total_bytes{};
        std::string configuration_digest;
        std::string data;                                            // received so far
        std::vector<std::pair<std::uint64_t, std::uint64_t>> chunks; // offset, length by index
        std::chrono::steady_clock::time_point expires;
        std::optional<boost::json::object> configuration; // verified, after END
    };

    struct DeploymentOutcome {
        std::string deployment_id;
        std::uint64_t revision{};
        std::string outcome; // committed, aborted, expired, failed, superseded, restored, restore_failed
        std::string message;
    };

    [[nodiscard]] auto handle_request_object(const transport::ControlPeer& peer, const boost::json::object& request)
        -> boost::json::object;
    [[nodiscard]] auto authorize_mutation(const transport::ControlPeer& peer,
                                          const std::string& request_id,
                                          const std::string& request_type) const -> std::optional<boost::json::object>;
    void expire_prepared_locked(std::chrono::steady_clock::time_point now);
    void record_outcome_locked(const PreparedDeployment& prepared, const std::string& outcome);
    void record_history_locked(DeploymentOutcome outcome);
    // The deployment writer keeps this snapshot stable during disk I/O.
    [[nodiscard]] std::string persist_active(const ActiveDeployment& active) const;
    [[nodiscard]] auto state_name_locked() const -> std::string;
    [[nodiscard]] auto handle_hello(const boost::json::object& request) const -> boost::json::object;
    [[nodiscard]] auto handle_get_node_info(const boost::json::object& request) const -> boost::json::object;
    [[nodiscard]] auto handle_get_peers(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_peer_announce(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_list_deployments(const boost::json::object& request) const -> boost::json::object;
    [[nodiscard]] auto handle_prepare_deployment(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_commit_deployment(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_abort_deployment(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_get_stream_status(const boost::json::object& request) const -> boost::json::object;
    [[nodiscard]] auto handle_get_network_configuration(const boost::json::object& request) const -> boost::json::object;
    [[nodiscard]] auto handle_recover_stream(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_begin_transfer(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_configuration_chunk(const boost::json::object& request) -> boost::json::object;
    [[nodiscard]] auto handle_end_transfer(const boost::json::object& request) -> boost::json::object;
    void expire_transfers_locked(std::chrono::steady_clock::time_point now);

    void expire_peers_locked();
    void load_peers_from_disk();
    void persist_peers_to_disk() const;

    ControlNodeDescriptor descriptor_;
    ControlPlaneOptions options_;
    // Acquire the deployment writer before mutex_ when changing prepared_
    // or active_. Readers need only mutex_, including during host activation.
    std::mutex deployment_writer_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, PeerEntry> peers_;
    std::unordered_map<std::string, PreparedDeployment> prepared_; // key: deployment_id#revision
    std::optional<ActiveDeployment> active_;
    std::vector<DeploymentOutcome> history_; // bounded, newest last
    std::unordered_map<std::string, ConfigurationTransfer> transfers_;
};

} // namespace s7

#endif // S7RUNTIME_INCLUDE_S7_CONTROL_PLANE_HPP

