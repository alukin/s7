// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/runtime_service.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <limits>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

#include <boost/system/error_code.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <openssl/asn1.h>
#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include "s7/io.hpp"
#include "s7/hardware_plugin.hpp"
#include "s7/net.hpp"
#include "s7/net_frames.hpp"
#include "s7/net_arrays.hpp"
#include "s7/element_registry.hpp"
#include "s7/platform.hpp"
#include <s7/json_parse.hpp>

namespace s7 {
namespace {

// Returns the canonical lower-case form, or nullopt if the text is not a UUID.
[[nodiscard]] auto canonical_uuid(const std::string& text) -> std::optional<std::string>
{
    if (text.size() != 36) {
        return std::nullopt;
    }
    try {
        return boost::uuids::to_string(boost::uuids::string_generator{}(text));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

// Offset of grid step n from its origin: n / rate seconds, rounded once to
// ns, exactly like the graph's model time.
std::int64_t grid_offset_ns(const std::int64_t step, const Rate& rate)
{
    return rate.step_time_ns(static_cast<std::uint64_t>(step));
}

// The first grid step due at or after `elapsed_ns` from the origin.
std::int64_t first_grid_step_at(const std::int64_t elapsed_ns, const Rate& rate)
{
    return static_cast<std::int64_t>(rate.first_step_at_ns(elapsed_ns));
}

const boost::json::object& expect_object(const boost::json::value& value, const std::string_view name) {
    if (!value.is_object()) {
        throw std::invalid_argument("Expected object for '" + std::string(name) + "'.");
    }
    return value.as_object();
}

const boost::json::array& expect_array(const boost::json::object& object, const std::string_view key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->value().is_array()) {
        throw std::invalid_argument("Expected array field '" + std::string(key) + "'.");
    }
    return it->value().as_array();
}

std::string expect_string(const boost::json::object& object, const std::string_view key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->value().is_string()) {
        throw std::invalid_argument("Expected string field '" + std::string(key) + "'.");
    }
    return it->value().as_string().c_str();
}

void validate_data_server(const RuntimeSchemaDefinition& definition)
{
    const auto& data = definition.data_server;
    if (data.security != "mtls" && data.security != "trusted_plaintext") {
        throw std::invalid_argument("websocket.data_server.security must be 'mtls' or 'trusted_plaintext'.");
    }
    if (!data.enabled) return;
    if (!definition.server.enabled || !definition.server.tls.enabled || !definition.server.tls.require_client_cert) {
        throw std::invalid_argument("A separate data listener requires an enabled mTLS control server with required client certificates.");
    }
    if (data.port && data.port == definition.server.port) {
        throw std::invalid_argument("Separate control and data listeners must use different ports.");
    }
}

auto listener_url(const bool secure, const std::string& bind_address, const std::string& advertise_address,
                  const std::uint16_t port) -> std::string
{
    auto host = advertise_address.empty() ? bind_address : advertise_address;
    if (host.empty() || host == "0.0.0.0") host = "127.0.0.1";
    if (host == "::") host = "::1";
    if (host.find(':') != std::string::npos) host = "[" + host + "]";
    return std::string(secure ? "wss://" : "ws://") + host + ":" + std::to_string(port);
}

bool get_bool(const boost::json::object& object, const std::string_view key, bool default_value) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return default_value;
    }
    if (!it->value().is_bool()) {
        throw std::invalid_argument("Expected boolean field '" + std::string(key) + "'.");
    }
    return it->value().as_bool();
}

double get_f64(const boost::json::object& object, const std::string_view key, double default_value) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return default_value;
    }
    if (it->value().is_double()) {
        return it->value().as_double();
    }
    if (it->value().is_int64()) {
        return static_cast<double>(it->value().as_int64());
    }
    if (it->value().is_uint64()) {
        return static_cast<double>(it->value().as_uint64());
    }
    throw std::invalid_argument("Expected floating-point field '" + std::string(key) + "'.");
}

std::uint64_t get_u64(const boost::json::object& object, const std::string_view key, std::uint64_t default_value) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return default_value;
    }

    if (it->value().is_uint64()) {
        return it->value().as_uint64();
    }

    if (it->value().is_int64()) {
        const auto signed_value = it->value().as_int64();
        if (signed_value < 0) {
            throw std::invalid_argument("Field '" + std::string(key) + "' must be non-negative.");
        }
        return static_cast<std::uint64_t>(signed_value);
    }

    throw std::invalid_argument("Expected unsigned integer field '" + std::string(key) + "'.");
}

std::uint16_t get_u16_port(const boost::json::object& object, const std::string_view key, const std::uint16_t default_value)
{
    const auto value = get_u64(object, key, default_value);
    if (value > 0xFFFFu) {
        throw std::invalid_argument("Field '" + std::string(key) + "' exceeds uint16 port range.");
    }
    return static_cast<std::uint16_t>(value);
}

RuntimeSchemaDefinition parse_schema_definition(const boost::json::value& json_value) {
    const auto& root = expect_object(json_value, "root");

    RuntimeSchemaDefinition definition;
    definition.name = expect_string(root, "name");
    if (const auto* order = root.if_contains("causal_order")) {
        if (!order->is_array()) throw std::invalid_argument("'causal_order' must be an array of element IDs.");
        definition.causal_order.emplace();
        for (const auto& id : order->as_array()) {
            if (!id.is_string()) throw std::invalid_argument("'causal_order' must contain only element IDs.");
            definition.causal_order->emplace_back(id.as_string());
        }
    }
    if (const auto* dt = root.if_contains("dt")) {
        if (!dt->is_number()) {
            throw std::invalid_argument("'dt' must be a positive number of seconds.");
        }
        definition.dt = dt->to_number<double>();
    }
    definition.exposed_inputs = parse_exposed_ports(root, "exposed_inputs");
    definition.exposed_outputs = parse_exposed_ports(root, "exposed_outputs");

    for (const auto& element_value : expect_array(root, "elements")) {
        const auto& element_obj = expect_object(element_value, "element");

        JsonElementDefinition element;
        element.id = expect_string(element_obj, "id");
        element.type = expect_string(element_obj, "type");

        const auto params_it = element_obj.find("params");
        if (params_it != element_obj.end()) {
            if (!params_it->value().is_object()) {
                throw std::invalid_argument("Expected object field 'params'.");
            }
            element.params = params_it->value().as_object();
        }

        if (const auto schema_it = element_obj.find("schema"); schema_it != element_obj.end()) {
            if (!schema_it->value().is_object()) {
                throw std::invalid_argument("Expected object field 'schema'.");
            }
            element.nested_schema = schema_it->value();
        }

        definition.elements.push_back(std::move(element));
    }

    static const boost::json::array no_connections; // "connections" may be omitted, as in every S7 schema
    for (const auto& connection_value : root.contains("connections") ? expect_array(root, "connections") : no_connections) {
        const auto& connection_obj = expect_object(connection_value, "connection");

        JsonConnectionDefinition connection;
        connection.from_element = expect_string(connection_obj, "from_element");
        connection.from_port = get_u64(connection_obj, "from_port", 0);
        connection.to_element = expect_string(connection_obj, "to_element");
        connection.to_port = get_u64(connection_obj, "to_port", 0);

        definition.connections.push_back(std::move(connection));
    }

    const auto websocket_it = root.find("websocket");
    if (websocket_it != root.end()) {
        const auto& websocket_obj = expect_object(websocket_it->value(), "websocket");

        const auto server_it = websocket_obj.find("server");
        if (server_it != websocket_obj.end()) {
            const auto& server_obj = expect_object(server_it->value(), "server");
            definition.server.enabled = get_bool(server_obj, "enabled", false);
            definition.server.port = get_u16_port(server_obj, "port", 0);
            if (server_obj.contains("advertise_address")) definition.server.advertise_address = expect_string(server_obj, "advertise_address");
            if (const auto bind_it = server_obj.find("bind_address"); bind_it != server_obj.end()) {
                if (!bind_it->value().is_string()) {
                    throw std::invalid_argument("Expected string field 'websocket.server.bind_address'.");
                }
                definition.server.bind_address = std::string(bind_it->value().as_string());
            }
            if (const auto tls_it = server_obj.find("tls"); tls_it != server_obj.end()) {
                const auto& tls_obj = expect_object(tls_it->value(), "websocket.server.tls");
                definition.server.tls.enabled = get_bool(tls_obj, "enabled", false);
                if (const auto cert_it = tls_obj.find("cert_file"); cert_it != tls_obj.end() && cert_it->value().is_string()) {
                    definition.server.tls.cert_file = cert_it->value().as_string().c_str();
                }
                if (const auto key_it = tls_obj.find("key_file"); key_it != tls_obj.end() && key_it->value().is_string()) {
                    definition.server.tls.key_file = key_it->value().as_string().c_str();
                }
                if (const auto ca_it = tls_obj.find("ca_file"); ca_it != tls_obj.end() && ca_it->value().is_string()) {
                    definition.server.tls.ca_file = ca_it->value().as_string().c_str();
                }
                definition.server.tls.require_client_cert = get_bool(tls_obj, "require_client_cert", true);
            }
        }

        if (const auto* value = websocket_obj.if_contains("data_server")) {
            const auto& data = expect_object(*value, "websocket.data_server");
            definition.data_server.enabled = get_bool(data, "enabled", false);
            definition.data_server.port = get_u16_port(data, "port", 0);
            if (data.contains("bind_address")) definition.data_server.bind_address = expect_string(data, "bind_address");
            if (data.contains("advertise_address")) definition.data_server.advertise_address = expect_string(data, "advertise_address");
            if (data.contains("security")) definition.data_server.security = expect_string(data, "security");
        }
        validate_data_server(definition);

        const auto client_it = websocket_obj.find("client");
        if (client_it != websocket_obj.end()) {
            const auto& client_obj = expect_object(client_it->value(), "client");
            definition.client.enabled = get_bool(client_obj, "enabled", false);
            const auto url_it = client_obj.find("url");
            if (url_it != client_obj.end()) {
                if (!url_it->value().is_string()) {
                    throw std::invalid_argument("Expected string field 'websocket.client.url'.");
                }
                definition.client.url = url_it->value().as_string().c_str();
            }
            if (const auto uuid_it = client_obj.find("node_uuid"); uuid_it != client_obj.end()) {
                const auto uuid = uuid_it->value().is_string() ? canonical_uuid(std::string(uuid_it->value().as_string())) : std::nullopt;
                if (!uuid) throw std::invalid_argument("Expected a UUID in field 'websocket.client.node_uuid'.");
                definition.client.node_uuid = *uuid;
            }
            if (const auto tls_it = client_obj.find("tls"); tls_it != client_obj.end()) {
                const auto& tls_obj = expect_object(tls_it->value(), "websocket.client.tls");
                definition.client.tls.enabled = get_bool(tls_obj, "enabled", false);
                if (const auto cert_it = tls_obj.find("cert_file"); cert_it != tls_obj.end() && cert_it->value().is_string()) {
                    definition.client.tls.cert_file = cert_it->value().as_string().c_str();
                }
                if (const auto key_it = tls_obj.find("key_file"); key_it != tls_obj.end() && key_it->value().is_string()) {
                    definition.client.tls.key_file = key_it->value().as_string().c_str();
                }
                if (const auto ca_it = tls_obj.find("ca_file"); ca_it != tls_obj.end() && ca_it->value().is_string()) {
                    definition.client.tls.ca_file = ca_it->value().as_string().c_str();
                }
                definition.client.tls.require_client_cert = get_bool(tls_obj, "require_client_cert", true);
            }
        }
    }

    const auto simulation_it = root.find("simulation");
    if (simulation_it != root.end()) {
        const auto& simulation_obj = expect_object(simulation_it->value(), "simulation");
        definition.simulation.enabled = true;
        definition.simulation.periods = get_u64(simulation_obj, "periods", 20);
        definition.simulation.sample_rate_hz = get_u64(simulation_obj, "sample_rate_hz", 1);
        definition.simulation.frequency_hz = get_f64(simulation_obj, "frequency_hz", 1.0);
    }

    if (const auto control_it = root.find("control"); control_it != root.end()) {
        const auto& control_obj = expect_object(control_it->value(), "control");
        definition.control.studio_key_purpose_oid = expect_string(control_obj, "studio_key_purpose_oid");
        definition.control.studio_certificate_sha256 = expect_string(control_obj, "studio_certificate_sha256");
        auto& fingerprint = definition.control.studio_certificate_sha256;
        std::erase(fingerprint, ':');
        std::ranges::transform(fingerprint, fingerprint.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (fingerprint.size() != 64 || !std::ranges::all_of(fingerprint, [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)); })) {
            throw std::invalid_argument("control.studio_certificate_sha256 must be a SHA-256 fingerprint (64 hex digits).");
        }
    }

    if (const auto clock_it = root.find("clock"); clock_it != root.end()) {
        const auto& clock_obj = expect_object(clock_it->value(), "clock");
        definition.clock.max_error_ms = get_f64(clock_obj, "max_error_ms", definition.clock.max_error_ms);
        definition.clock.assume_synchronized = get_bool(clock_obj, "assume_synchronized", false);
        if (!std::isfinite(definition.clock.max_error_ms) || definition.clock.max_error_ms <= 0.0) {
            throw std::invalid_argument("clock.max_error_ms must be a positive number.");
        }
    }

    if (const auto execution_it = root.find("execution"); execution_it != root.end()) {
        const auto& execution_obj = expect_object(execution_it->value(), "execution");
        definition.execution.step_rate_hz = get_f64(execution_obj, "step_rate_hz", 0.0);
        if (!std::isfinite(definition.execution.step_rate_hz) || definition.execution.step_rate_hz < 0.0) {
            throw std::invalid_argument("execution.step_rate_hz must be a non-negative number.");
        }
    }

    return definition;
}

auto configured_model_time_rate(const RuntimeSchemaDefinition& definition) -> std::optional<Rate>
{
    if (definition.dt) return Rate::from_seconds(*definition.dt);
    if (definition.simulation.enabled && definition.simulation.sample_rate_hz > 0)
        return Rate::reduced(definition.simulation.sample_rate_hz, 1);
    if (definition.execution.step_rate_hz > 0.0) return Rate::from_hz(definition.execution.step_rate_hz);
    return std::nullopt;
}

auto build_schema_from_definition(const RuntimeSchemaDefinition& definition,
                                  std::optional<Rate> model_time_rate = {}) -> std::unique_ptr<s7::Schema>
{
    auto schema = std::make_unique<s7::Schema>(definition.name);
    if (definition.causal_order) schema->set_causal_order(*definition.causal_order);
    auto& registry = s7::ElementRegistry::instance();
    s7::register_io_elements(registry);

    // A deployment supplies its own exact rate. Startup falls back to the
    // serving cadence only when neither dt nor a simulation rate is set.
    if (!model_time_rate) model_time_rate = configured_model_time_rate(definition);
    if (model_time_rate) schema->set_rate(*model_time_rate);

    // Elements are created exactly as every other S7 schema loader creates
    // them (SchemaLibraryLoader, ADR-030).
    for (const auto& element : definition.elements) {
        SchemaLibraryLoader::add_element(*schema, element.id, element.type, element.params, element.nested_schema, registry);
    }

    for (const auto& connection : definition.connections) {
        schema->connect(connection.from_element,
                        static_cast<std::size_t>(connection.from_port),
                        connection.to_element,
                        static_cast<std::size_t>(connection.to_port));
    }

    for (const auto& port : definition.exposed_inputs) schema->expose_input(port);
    for (const auto& port : definition.exposed_outputs) schema->expose_output(port);

    return schema;
}

[[nodiscard]] auto detect_os_family() -> std::string
{
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__FreeBSD__)
    return "freebsd";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

[[nodiscard]] auto detect_architecture() -> std::string
{
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm32";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#else
    return "unknown";
#endif
}


// Atomically (SECURITY_TODO S3): a crash never leaves a truncated identity behind.
void write_node_uuid_file(const std::filesystem::path& path, const std::string& node_uuid)
{
    try {
        platform::write_file_atomically(path, node_uuid + "\n");
    } catch (const std::exception& ex) {
        throw std::runtime_error("Could not write node UUID file '" + path.string() + "': " + ex.what());
    }
}

// Reads node_uuid.txt from the state directory. When the node has a certificate,
// its UUID is authoritative: it is stored on first start and must match afterwards.
[[nodiscard]] auto load_or_create_node_uuid(const std::filesystem::path& state_dir,
                                            const std::optional<std::string>& certificate_uuid) -> std::string
{
    const auto path = state_dir / "node_uuid.txt";
    std::optional<std::string> stored;
    if (std::filesystem::exists(path)) {
        std::ifstream in(path);
        std::string existing;
        std::getline(in, existing);
        // An existing file without a UUID is an error, not a reason to mint a
        // new identity: the node would silently become another node.
        stored = canonical_uuid(existing);
        if (!stored) {
            throw std::runtime_error("Node UUID file '" + path.string() + "' does not contain a valid UUID" +
                                     (existing.empty() ? " (it is empty)" : "") +
                                     ". Restore it, or remove it to give this node a new identity.");
        }
    }

    if (certificate_uuid) {
        if (stored && *stored != *certificate_uuid) {
            throw std::runtime_error("Node state directory '" + state_dir.string() + "' belongs to node " + *stored +
                                     ", but the certificate identifies node " + *certificate_uuid + ".");
        }
        if (!stored) {
            write_node_uuid_file(path, *certificate_uuid);
        }
        return *certificate_uuid;
    }

    if (stored) {
        return *stored;
    }
    const auto generated = boost::uuids::to_string(boost::uuids::random_generator()());
    write_node_uuid_file(path, generated);
    return generated;
}

[[nodiscard]] auto select_identity_certificate(const RuntimeSchemaDefinition& definition) -> std::optional<std::filesystem::path>
{
    if (definition.server.enabled && definition.server.tls.enabled && !definition.server.tls.cert_file.empty()) {
        return std::filesystem::path(definition.server.tls.cert_file);
    }
    if (definition.client.enabled && definition.client.tls.enabled && !definition.client.tls.cert_file.empty()) {
        return std::filesystem::path(definition.client.tls.cert_file);
    }
    return std::nullopt;
}

[[nodiscard]] auto read_certificate(const std::filesystem::path& certificate_path) -> std::unique_ptr<X509, decltype(&X509_free)>
{
    const auto certificate_path_string = certificate_path.string();
    BIO* bio = BIO_new_file(certificate_path_string.c_str(), R"(r)");
    if (!bio) {
        throw std::runtime_error("Could not open node certificate: '" + certificate_path_string + "'.");
    }

    std::unique_ptr<BIO, decltype(&BIO_free)> bio_guard(bio, BIO_free);
    std::unique_ptr<X509, decltype(&X509_free)> certificate(
        PEM_read_bio_X509(bio_guard.get(), nullptr, nullptr, nullptr),
        X509_free);
    if (!certificate) {
        const std::string message = "Could not parse PEM certificate: '" + certificate_path_string + "'.";
        throw std::runtime_error{message};
    }

    return certificate;
}

[[nodiscard]] auto certificate_common_name(X509* certificate, const std::string& certificate_path_string) -> std::string
{
    const X509_NAME* subject = X509_get_subject_name(certificate);
    if (!subject) {
        throw std::runtime_error("Certificate subject is missing in '" + certificate_path_string + "'.");
    }

    const int cn_index = X509_NAME_get_index_by_NID(subject, NID_commonName, -1);
    if (cn_index < 0) {
        throw std::runtime_error("Certificate does not contain a common name: '" + certificate_path_string + "'.");
    }

    const X509_NAME_ENTRY* cn_entry = X509_NAME_get_entry(subject, cn_index);
    if (!cn_entry) {
        throw std::runtime_error("Could not read common name from certificate: '" + certificate_path_string + "'.");
    }

    const ASN1_STRING* cn_string = X509_NAME_ENTRY_get_data(cn_entry);
    if (!cn_string) {
        throw std::runtime_error("Common name entry is empty in certificate: '" + certificate_path_string + "'.");
    }

    unsigned char* utf8 = nullptr;
    const int len = ASN1_STRING_to_UTF8(&utf8, cn_string);
    if (len < 0 || !utf8) {
        throw std::runtime_error("Failed to convert certificate common name to UTF-8: '" + certificate_path_string + "'.");
    }

    const auto utf8_deleter = [](unsigned char* ptr) { OPENSSL_free(ptr); };
    std::unique_ptr<unsigned char, decltype(utf8_deleter)> utf8_guard(utf8, utf8_deleter);
    return std::string(reinterpret_cast<char*>(utf8_guard.get()), static_cast<std::size_t>(len));
}

// Extracts node_uuid from the SAN URI spiffe://s7/node/<node_uuid>. The certificate
// must carry exactly one such identity.
[[nodiscard]] auto certificate_node_uuid(X509* certificate, const std::string& certificate_path_string) -> std::string
{
    constexpr std::string_view prefix = "spiffe://s7/node/";
    const auto names_deleter = [](GENERAL_NAMES* names) { GENERAL_NAMES_free(names); };
    std::unique_ptr<GENERAL_NAMES, decltype(names_deleter)> names(
        static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(certificate, NID_subject_alt_name, nullptr, nullptr)),
        names_deleter);

    std::set<std::string> node_uuids;
    const int count = names ? sk_GENERAL_NAME_num(names.get()) : 0;
    for (int index = 0; index < count; ++index) {
        const GENERAL_NAME* name = sk_GENERAL_NAME_value(names.get(), index);
        if (name->type != GEN_URI) {
            continue;
        }
        const ASN1_IA5STRING* uri = name->d.uniformResourceIdentifier;
        const std::string_view text(reinterpret_cast<const char*>(ASN1_STRING_get0_data(uri)),
                                    static_cast<std::size_t>(ASN1_STRING_length(uri)));
        if (!text.starts_with(prefix)) {
            continue;
        }
        const auto node_uuid = canonical_uuid(std::string(text.substr(prefix.size())));
        if (!node_uuid) {
            throw std::runtime_error("Certificate '" + certificate_path_string + "' has an invalid S7 node URI: '" +
                                     std::string(text) + "'.");
        }
        node_uuids.insert(*node_uuid);
    }

    if (node_uuids.empty()) {
        throw std::runtime_error("Certificate '" + certificate_path_string +
                                 "' has no SAN URI of the form spiffe://s7/node/<node_uuid>.");
    }
    if (node_uuids.size() > 1) {
        throw std::runtime_error("Certificate '" + certificate_path_string + "' names more than one S7 node.");
    }
    return *node_uuids.begin();
}

[[nodiscard]] auto certificate_fingerprint_sha256(X509* certificate, const std::string& certificate_path_string) -> std::string
{
    unsigned int digest_len = 0;
    unsigned char digest[EVP_MAX_MD_SIZE];
    if (X509_digest(certificate, EVP_sha256(), digest, &digest_len) != 1 || digest_len == 0) {
        throw std::runtime_error("Failed to compute certificate fingerprint: '" + certificate_path_string + "'.");
    }

    std::ostringstream hex;
    hex << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < digest_len; ++i) {
        hex << std::setw(2) << static_cast<int>(digest[i]);
    }
    return hex.str();
}

// Takes an exclusive lock on the state directory for the life of the process,
// so that two runtimes never share one node identity and peer cache.
[[nodiscard]] auto lock_state_dir(const std::filesystem::path& state_dir) -> platform::FileLock
{
    auto lock = platform::FileLock::try_lock(state_dir / "runtime.lock");
    if (!lock) {
        throw std::runtime_error("Node state directory '" + state_dir.string() +
                                 "' is in use by another runtime; give each node its own --state-dir.");
    }
    return std::move(*lock);
}

[[nodiscard]] auto build_control_descriptor(const std::string& node_uuid,
                                            const transport::RuntimeNetEndpointPtr& endpoint,
                                            const RuntimeSchemaDefinition& definition,
                                            ControlNodeDescriptor descriptor) -> ControlNodeDescriptor
{
    descriptor.node_uuid = node_uuid;
    descriptor.node_name = "node-" + node_uuid.substr(0, 8);
    descriptor.display_name = descriptor.node_name;
    descriptor.instance_id = boost::uuids::to_string(boost::uuids::random_generator()());
    {
        const auto now = std::chrono::system_clock::now();
        const std::time_t now_time = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
#if defined(_WIN32)
        gmtime_s(&tm, &now_time);
#else
        gmtime_r(&now_time, &tm);
#endif
        std::ostringstream stamp;
        stamp << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
        descriptor.started_at = stamp.str();
    }
    descriptor.os_family = detect_os_family();
    descriptor.os_version = "unknown";
    descriptor.architecture = detect_architecture();
    descriptor.target_triple = descriptor.architecture + "-" + descriptor.os_family;
    descriptor.listen_url = definition.server.enabled
        ? ((definition.server.tls.enabled ? "wss://" : "ws://") + std::string("127.0.0.1:") + std::to_string(definition.server.port))
        : std::string{};

    std::set<std::string> unique_types;
    for (const auto& element_desc : ElementRegistry::instance().all_descriptors()) {
        unique_types.insert(element_desc.type_name());
    }
    descriptor.element_types.assign(unique_types.begin(), unique_types.end());

    ControlLibraryInfo registry_library;
    registry_library.library_id = "runtime-registry";
    registry_library.kind = "builtin";
    registry_library.version = S7_PROJECT_VERSION;
    registry_library.target_triple = descriptor.target_triple;
    registry_library.origin = "registry";
    registry_library.elements = descriptor.element_types;
    descriptor.libraries.emplace_back(std::move(registry_library));

    if (endpoint && endpoint->backend_name() == "http2") {
        descriptor.hardware_capabilities.push_back("net:websocket");
    }
    return descriptor;
}
} // namespace

// Compiles deployed graph fragments and swaps the running graph on commit.
class RuntimeService::GraphHost final : public DeploymentHost {
public:
    explicit GraphHost(RuntimeService& service) : service_(service) {}

    struct StagedGraph final : StagedConfiguration {
        ActiveGraph runtime;
        std::vector<transport::DataPeer> data_peers;
        std::optional<std::int64_t> model_time_step_ns;
        std::optional<Rate> model_time_rate;
        PacingSource pacing_source{PacingSource::Clock};
    };

    auto stage(const NodePart& part) -> std::unique_ptr<StagedConfiguration> override
    {
        const auto& node_schema = part.schema;
        // A deployment carries a graph only; node settings stay with the node.
        for (const auto* key : {"websocket", "simulation", "execution", "control", "clock"}) {
            if (node_schema.contains(key)) {
                throw std::invalid_argument(std::string{"A deployed graph must not contain node settings ('"} + key + "').");
            }
        }
        const auto definition = JsonSchemaLoader::load_from_json(node_schema);
        const auto& data = service_.definition_.data_server;
        const bool network_graph = std::ranges::any_of(definition.elements, [](const auto& element) {
            return element.type == "NetSink" || element.type == "NetSource" ||
                   element.type == "NetFrameSink" || element.type == "NetFrameSource" ||
                   element.type == "NetArraySink" || element.type == "NetArraySource";
        });
        if (network_graph && data.enabled && (part.data_endpoint.empty() || part.data_security != data.security)) {
            throw std::invalid_argument("Deployed node data_endpoint/data_security must match its separate data listener policy.");
        }
        for (const auto& peer : part.data_peers) {
            if (peer.trusted_plaintext && (!data.enabled || data.security != "trusted_plaintext")) {
                throw std::invalid_argument("This node has not enabled trusted_plaintext data transport.");
            }
            if (!peer.trusted_plaintext && (service_.definition_.server.tls.enabled || service_.definition_.client.tls.enabled) &&
                !transport::parse_ws_url(peer.url).secure) {
                throw std::invalid_argument("Plaintext data endpoints require explicit trusted_plaintext policy.");
            }
        }
        // A node in an explicit boundary pair runs the pair's static schedule (ADR-027).
        if (part.paired_boundaries && !definition.causal_order)
            throw std::invalid_argument("A deployed network graph requires a validated causal schedule; deploy it with the current Studio or s7ctl.");
        auto staged = prepare(definition, part.model_time_rate, part.receive_from, part.paired_boundaries);
        if (staged->pacing_source == PacingSource::Clock) staged->model_time_step_ns = part.model_time_step_ns;
        staged->data_peers = part.data_peers;
        return staged;
    }

    // Startup and deployment prepare the same graph. The caller selects any
    // wall-clock grid separately from the model's exact rate.
    auto prepare(const RuntimeSchemaDefinition& definition, std::optional<Rate> model_time_rate = {},
                 std::string_view receive_from = {}, bool paired_boundaries = false) -> std::unique_ptr<StagedGraph>
    {
        const auto schema = build_schema_from_definition(definition, model_time_rate);
        model_time_rate = schema->rate();
        auto staged = std::make_unique<StagedGraph>();
        staged->model_time_rate = model_time_rate;
        auto graph = Compiler::compile(*schema, service_.runtime_instance_uuid_, create_schema_instance_uuid());
        static_cast<void>(bind_network_endpoint(graph, service_.network_endpoint_));
        const bool hardware = hardware::has_hardware_boundary(graph);
        if (!receive_from.empty()) {
            const auto input = graph.elements.find(std::string(receive_from));
            if (input == graph.elements.end() || input->second->type_name() != "NetFrameSource")
                throw std::invalid_argument("Frame receive pacing requires the selected NetFrameSource.");
            if (dynamic_cast<const NetFrameSource&>(*input->second).latency_samples())
                throw std::invalid_argument("Frame receive pacing requires latency_samples = 0 on its pacing source.");
            if (paired_boundaries && graph.domains.size() != 1)
                throw std::invalid_argument("Distributed static schedules require one rate domain.");
            if (hardware || graph.rates.at(input->first) != model_time_rate)
                throw std::invalid_argument("Frame receive pacing requires a model-rate pacing input and no device pacing master.");
            staged->runtime.pacing_input = dynamic_cast<NetFrameSource*>(input->second.get());
            staged->pacing_source = PacingSource::Receive;
        }
        if (hardware || staged->runtime.pacing_input) {
            NetFrameSink* sink = nullptr;
            NetFrameSource* source = nullptr;
            std::size_t boundaries = 0;
            for (const auto& [id, element] : graph.elements) {
                if (dynamic_cast<const PacketBoundary*>(element.get()) || dynamic_cast<const NetArrayElement*>(element.get()))
                    ++boundaries;
                if (auto* tx = dynamic_cast<NetFrameSink*>(element.get())) sink = tx;
                if (auto* rx = dynamic_cast<NetFrameSource*>(element.get())) source = rx;
            }
            if (boundaries == 2 && sink && source) {
                // The duplex capture owner knows the exact send-phase length.
                // The receive-paced owner may only use the already admitted input.
                sink->enable_block_publishing();
                if (staged->runtime.pacing_input) staged->runtime.packet_output = sink;
            }
        }
        // The plugin decides: it returns nothing for a graph without hardware.
        if (service_.live_run_factory_ && model_time_rate) {
            const auto paths = hardware::provider_library_paths(service_.provider_libraries_);
            staged->runtime.live.reset(service_.live_run_factory_(graph, *model_time_rate, paths));
        }
        if (!staged->runtime.live) {
            if (hardware && !model_time_rate) {
                throw std::runtime_error("A graph with hardware elements needs the diagram's model-time step (dt).");
            }
            if (hardware) throw std::runtime_error("Hardware execution requires the matching S7 hardware plugins.");
            staged->runtime.owned = std::make_unique<NodeRuntime>(std::move(graph));
            staged->runtime->set_model_time_rate(model_time_rate);
        }
        if (staged->runtime.live) {
            if (!receive_from.empty()) throw std::invalid_argument("A device run cannot select frame receive pacing.");
            staged->pacing_source = PacingSource::Device;
        }
        return staged;
    }

    void activate(StagedConfiguration& staged, const DeploymentActivation activation) override
    {
        auto& graph = dynamic_cast<StagedGraph&>(staged);
        if (!graph.runtime) {
            throw std::logic_error("Staged graph was already activated.");
        }
        const auto now = clock::utc_now_ns();
        const auto activate_at = activation.at_utc_ns.value_or(now);
        const auto origin = activation.grid_origin_utc_ns.value_or(activate_at);
        GraphPacing pacing{graph.model_time_step_ns, origin, graph.model_time_rate, graph.pacing_source};
        if (pacing.period_ns && pacing.rate) pacing.grid_slot_offset = first_grid_step_at(activate_at - origin, *pacing.rate);
        if (activate_at > now) {
            // The serving loop installs it at that time; the current graph runs until then.
            std::lock_guard<std::mutex> lock(service_.state_mutex_);
            service_.pending_ = PendingGraph{std::move(graph.runtime), graph.data_peers, pacing, activate_at};
            ++service_.activation_revision_;
            return;
        }
        std::lock_guard write(service_.graph_write_mutex_);
        const auto revision = service_.activation_revision_.load();
        service_.install_graph(std::move(graph.runtime), graph.data_peers, pacing);
        {
            std::lock_guard<std::mutex> lock(service_.state_mutex_);
            // A newer scheduled commit may have arrived while the transport was configured.
            if (service_.activation_revision_.load() == revision) service_.pending_.reset();
        }
    }

    auto execution_state() const -> std::string override
    {
        return service_.stepping_.load() ? "stepping" : "not_stepping";
    }

    auto execution_timing() const -> boost::json::object override { return service_.execution_timing(); }

private:
    RuntimeService& service_;
};

RuntimeSchemaDefinition JsonSchemaLoader::load_from_json(const boost::json::value& json) {
    return parse_schema_definition(json);
}

RuntimeSchemaDefinition JsonSchemaLoader::load_from_file(const std::string& file_path) {
    std::ifstream in(file_path);
    if (!in) {
        throw std::runtime_error("Could not open schema file: '" + file_path + "'.");
    }

    std::ostringstream buffer;
    buffer << in.rdbuf();

    boost::system::error_code ec;
    const auto parsed = s7::parse_json(buffer.str(), ec);
    if (ec) {
        throw std::runtime_error("JSON parsing failed for '" + file_path + "': " + ec.message());
    }

    return parse_schema_definition(parsed);
}

// A queued handler can outlive the endpoint registration. Serialize entry
// and teardown independently of the graph and control-plane state locks.
struct RuntimeService::ControlDispatch {
    std::mutex mutex;
    ControlPlane* target{};
};

RuntimeService::RuntimeService(RuntimeSchemaDefinition definition, std::filesystem::path state_dir, transport::TransportLimits limits)
    : definition_(std::move(definition))
    , state_dir_(std::move(state_dir))
    , runtime_instance_uuid_()
    , control_plane_(nullptr)
    , network_endpoint_(nullptr)
{
    validate_data_server(definition_);
    if (state_dir_.empty()) {
        throw std::invalid_argument("RuntimeService requires a node state directory.");
    }
    std::filesystem::create_directories(state_dir_);
    state_dir_lock_ = lock_state_dir(state_dir_);

    // Producer sequence reservations live in the node state directory.
    if (definition_.server.enabled || definition_.client.enabled) {
        network_endpoint_ = std::make_shared<s7::transport::BeastRuntimeNetEndpoint>(limits, state_dir_.string());
    } else {
        network_endpoint_ = std::make_shared<s7::transport::InMemoryRuntimeNetEndpoint>();
    }

    ControlNodeDescriptor descriptor;
    std::optional<std::string> certificate_uuid;
    if (const auto path = select_identity_certificate(definition_)) {
        const auto certificate = read_certificate(*path);
        const auto file = path->string();
        certificate_uuid = certificate_node_uuid(certificate.get(), file);
        descriptor.identity_certificate_file = file;
        descriptor.identity_certificate_common_name = certificate_common_name(certificate.get(), file);
        descriptor.identity_certificate_fingerprint_sha256 = certificate_fingerprint_sha256(certificate.get(), file);
    }
    runtime_instance_uuid_ = load_or_create_node_uuid(state_dir_, certificate_uuid);

    if (const auto beast = std::dynamic_pointer_cast<transport::BeastRuntimeNetEndpoint>(network_endpoint_)) {
        beast->set_node_uuid(runtime_instance_uuid_); // the identity plain WebSocket peers know this node by
    }
    graph_host_ = std::make_shared<GraphHost>(*this);
    control_plane_ = std::make_unique<ControlPlane>(
        build_control_descriptor(runtime_instance_uuid_, network_endpoint_, definition_, std::move(descriptor)),
        ControlPlaneOptions{
            .storage_dir = state_dir_,
            .authorization = definition_.control,
            .deployment_host = graph_host_,
            .log = [](const std::string& line) { std::cerr << line << '\n'; },
            .network = network_endpoint_,
            .on_stream_recovered = [this] { ++stream_recoveries_; },
            .clock_sync = [this] { return clock_sync(); },
            .max_clock_error_ns = static_cast<std::int64_t>(definition_.clock.max_error_ms * 1e6),
            .network_info = [this] {
                boost::json::object network;
                const auto& control = definition_.server;
                if (control.enabled) network["listen_url"] = listener_url(control.tls.enabled, control.bind_address,
                    control.advertise_address, control_port_.load() ? control_port_.load() : control.port);
                const auto& data = definition_.data_server;
                if (data.enabled) {
                    network["data_listen_url"] = listener_url(data.security == "mtls", data.bind_address, data.advertise_address,
                        data_port_.load() ? data_port_.load() : data.port);
                    network["data_security"] = data.security;
                    network["separate_data_listener"] = true;
                }
                return network;
            },
            .execution_status = [this] {
                // ADR-029: a retry after a fault is inexact when elements with
                // private state had already stepped.
                boost::json::object execution{{"inexact_retry_faults", 0}, {"last_inexact_elements", boost::json::array{}}};
                // The published snapshot: graph_mutex_ may be held by a waiting step.
                std::lock_guard<std::mutex> lock(state_mutex_);
                execution["inexact_retry_faults"] = retry_.inexact_faults;
                boost::json::array elements;
                for (const auto& id : retry_.last_elements) elements.emplace_back(id);
                execution["last_inexact_elements"] = std::move(elements);
                return execution;
            },
        });

    if (const auto beast_endpoint = std::dynamic_pointer_cast<s7::transport::BeastRuntimeNetEndpoint>(network_endpoint_)) {
        dispatch_ = std::make_shared<ControlDispatch>();
        dispatch_->target = control_plane_.get();
        beast_endpoint->set_control_request_handler([dispatch = dispatch_](const transport::ControlPeer& peer,
                                                                          const std::string& request_json) {
            std::lock_guard lock(dispatch->mutex);
            if (!dispatch->target) {
                return std::string{"{\"type\":\"ERROR\",\"protocol_version\":1,\"code\":\"INTERNAL_ERROR\",\"message\":\"Control service unavailable\"}"};
            }
            return dispatch->target->handle_request_json(peer, request_json);
        });
    }
}

RuntimeService::~RuntimeService()
{
    if (dispatch_) {
        std::static_pointer_cast<transport::BeastRuntimeNetEndpoint>(network_endpoint_)->set_control_request_handler({});
        // Drain an admitted call before destroying anything it can access.
        std::lock_guard lock(dispatch_->mutex);
        dispatch_->target = nullptr;
    }
    {
        // The graph's network elements close their streams before the endpoint goes.
        std::lock_guard<std::mutex> lock(graph_mutex_);
        graph_ = {};
        retired_live_.clear();
    }
}

void RuntimeService::initialize_graph() {
    // A deployment committed before the node restarted takes precedence over
    // the startup schema.
    if (control_plane_->restore_deployment() == ControlPlane::RestoreOutcome::Restored) {
        return;
    }
    auto staged = graph_host_->prepare(definition_);
    staged->runtime.startup_schema = true;
    graph_host_->activate(*staged, {});
}

auto RuntimeService::pacing() const -> GraphPacing
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return pacing_;
}

auto RuntimeService::execution_timing() const -> boost::json::object
{
    const auto current = pacing();
    if (current.source == PacingSource::Idle) return {{"pacing", "none"}, {"steps", step_count()}};
    if (current.source == PacingSource::Device || current.source == PacingSource::Receive)
        return {{"pacing", current.source == PacingSource::Device ? "device" : "receive"}, {"steps", step_count()}};
    if (current.period_ns) {
        return boost::json::object{
            {"pacing", "grid"},
            {"period_ns", *current.period_ns},
            {"origin_utc_ns", current.origin_utc_ns},
            {"steps", step_count()},
            {"lag_ns", lag_ns_.load()},
            {"max_lag_ns", max_lag_ns_.load()},
            {"rebases", grid_rebases_.load()},
        };
    }
    return boost::json::object{
        {"pacing", definition_.execution.step_rate_hz > 0.0 ? "rate" : "none"},
        {"step_rate_hz", definition_.execution.step_rate_hz},
        {"steps", step_count()},
    };
}

void RuntimeService::install_graph(ActiveGraph runtime, const std::vector<transport::DataPeer>& data_peers,
                                   const GraphPacing pacing)
{
    // The writer gate excludes steps. Device runs flush on their owner thread.
    if (graph_.owned) graph_.owned->flush_outputs();
    // URI and TLS setup can fail. Finish it before replacing the active graph.
    // The writer gate keeps the new graph from stepping until both are installed.
    if (const auto beast = std::dynamic_pointer_cast<transport::BeastRuntimeNetEndpoint>(network_endpoint_)) {
        beast->set_data_peers(data_peers, definition_.client.tls.enabled ? definition_.client.tls : definition_.server.tls);
    }
    {
        // The previous graph is destroyed under the lock: its network
        // elements release their streams before the new graph's first step
        // opens them again (and continues them). A device run is destroyed
        // by the thread that ran it.
        std::lock_guard<std::mutex> lock(graph_mutex_);
        auto previous = std::exchange(graph_, std::move(runtime));
        if (previous.live) retired_live_.push_back(std::move(previous.live));
        previous = {};
        std::lock_guard<std::mutex> state(state_mutex_);
        pacing_ = pacing;
        ++pacing_generation_;
        published_steps_ = graph_ ? graph_->step_count() : 0;
        retry_ = graph_ ? graph_->retry_exactness() : NodeRuntime::RetryExactness{};
        retry_generation_ = pacing_generation_;
        max_lag_ns_ = 0;
    }
}

bool RuntimeService::apply_due_activation()
{
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (!pending_ || clock::utc_now_ns() < pending_->activate_at_utc_ns) return false;
    }
    // A due activation and an immediate commit use the same writer gate.
    std::lock_guard write(graph_write_mutex_);
    std::optional<PendingGraph> due;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (!pending_ || clock::utc_now_ns() < pending_->activate_at_utc_ns) {
            return false;
        }
        due = std::exchange(pending_, std::nullopt);
    }
    install_graph(std::move(due->runtime), due->data_peers, due->pacing);
    return true;
}

auto RuntimeService::pending_activation_ns() const -> std::optional<std::int64_t>
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return pending_ ? std::optional<std::int64_t>{pending_->activate_at_utc_ns} : std::nullopt;
}

bool RuntimeService::step_generation(std::uint64_t generation, ServeStats& stats, transport::StreamHandle* input,
                                     std::chrono::steady_clock::time_point wake, const std::function<bool()>& interrupted)
{
    // A handle belongs to one graph generation and survives graph disposal. The
    // stepping thread can wait on it before taking ownership of the graph.
    std::size_t available = 1;
    std::uint64_t step = 0;
    if (input) {
        if (!input->valid()) {
            std::lock_guard write(graph_write_mutex_);
            std::lock_guard lock(graph_mutex_);
            if (generation != pacing_generation_ || !graph_) return false;
            if (graph_.packet_output) graph_.packet_output->prepare_stream();
            *input = graph_.pacing_input->pacing_handle();
        }
        step = published_steps_.load();
        available = transport::require_frame_streams(network_endpoint_)->await_frame_batch(*input, wake, interrupted);
        if (!available) return false;
    }
    std::lock_guard write(graph_write_mutex_);
    std::lock_guard lock(graph_mutex_);
    if (generation != pacing_generation_ || !graph_ ||
        (input && (graph_->step_count() != step || interrupted()))) return false;
    std::size_t count = 1;
    try {
        if (graph_.packet_output) {
            // One admitted input packet bounds this turn. Output packet size and
            // batch latency are enforced by the sink at its own sample rate.
            count = available;
            graph_.packet_output->begin_paced_block();
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (graph_.packet_output && (interrupted() || std::chrono::steady_clock::now() >= wake)) break;
            graph_->step();
            ++stats.steps;
        }
        if (graph_.packet_output) graph_.packet_output->finish_paced_block();
    } catch (...) {
        publish_step_state();
        throw;
    }
    publish_step_state();
    return true;
}

void RuntimeService::publish_step_state()
{
    published_steps_ = graph_->step_count();
    const auto& retry = graph_->retry_exactness();
    // Writers hold graph_mutex_. Acquire the state lock for control-plane
    // readers only when there is a new fault or deployment to publish.
    if (retry.inexact_faults != retry_.inexact_faults || retry_generation_ != pacing_generation_) {
        std::lock_guard<std::mutex> state(state_mutex_);
        retry_ = retry;
        retry_generation_ = pacing_generation_;
    }
}

bool RuntimeService::publish_step_state_if_current(const std::uint64_t generation)
{
    std::lock_guard lock(graph_mutex_);
    if (generation != pacing_generation_) return false;
    publish_step_state();
    return true;
}

auto RuntimeService::serve(const std::atomic<bool>& stop_requested, const std::optional<std::chrono::steady_clock::time_point> deadline,
                           std::ostream& out, std::ostream& err) -> ServeStats
{
    using steady = std::chrono::steady_clock;
    constexpr auto housekeeping_interval = std::chrono::milliseconds(100);
    constexpr auto max_sleep = std::chrono::milliseconds(50);
    ServeStats stats;
    const auto started = steady::now();
    auto next_housekeeping = started;
    auto last_behind_report = steady::time_point{};

    std::uint64_t generation = 0;
    GraphPacing current;
    transport::StreamHandle pacing_input{};
    bool have_generation = false;
    std::int64_t grid_index = 0;  // grid: index of the next step
    std::uint64_t inexact_reported = 0; // ADR-029 faults already logged for inexact_generation
    std::uint64_t inexact_generation = 0;
    auto next_rate_step = started; // rate: when the next step is due
    bool faulted = false;
    std::uint64_t recoveries_at_fault = 0;
    std::optional<std::uint64_t> device_done_generation;

    auto wake_limit = steady::time_point::max();
    auto sleep_until = [&](const steady::time_point wake) {
        auto until = std::min({wake, steady::now() + max_sleep, next_housekeeping, wake_limit});
        if (deadline) {
            until = std::min(until, *deadline);
        }
        std::this_thread::sleep_until(until);
    };

    while (true) {
        const auto now = steady::now();
        if (now >= next_housekeeping) {
            report_transport_errors(err);
            check_clock(err);
            next_housekeeping = now + housekeeping_interval;
        }
        if (stop_requested.load()) {
            stats.stopped_by_signal = true;
            break;
        }
        if (deadline && now >= *deadline) {
            break;
        }
        // Snapshot pending activation and pacing together on the common path.
        // Re-enter after installing a graph so both reflect its generation.
        wake_limit = steady::time_point::max();
        std::uint64_t revision;
        bool activation_due = false;
        bool generation_changed = false;
        {
            std::lock_guard<std::mutex> lock(state_mutex_);
            revision = activation_revision_.load();
            if (pending_) {
                const auto delay = pending_->activate_at_utc_ns - clock::utc_now_ns();
                activation_due = delay <= 0;
                wake_limit = now + std::chrono::nanoseconds(std::max<std::int64_t>(0, delay));
            }
            if (!have_generation || generation != pacing_generation_) {
                // A new graph: its own pacing, from its first step.
                generation_changed = true;
                have_generation = true;
                generation = pacing_generation_;
                current = pacing_;
                pacing_input = {};
                grid_index = current.period_ns
                    ? current.grid_slot_offset + static_cast<std::int64_t>(published_steps_.load()) : 0;
                next_rate_step = now;
                if (faulted) {
                    faulted = false;
                    out << "runtime.execution=resumed (new graph)\n";
                }
                if (current.source == PacingSource::Receive) out << "runtime.execution=receive\n";
                if (current.period_ns) {
                    out << "runtime.execution=grid period_ns=" << *current.period_ns << " origin_utc_ns=" << current.origin_utc_ns << '\n';
                }
            }
        }
        // A graph with hardware elements is paced by its device (ADR-030); a
        // device run ends with its graph, or when stopped, replaced or failed.
        if (generation_changed) destroy_retired_live();
        if (activation_due) {
            try {
                if (apply_due_activation()) out << "runtime.execution=activated\n";
            } catch (const std::exception& ex) {
                err << "runtime.activation.error=" << ex.what() << '\n';
            }
            continue;
        }
        if (current.source == PacingSource::Idle) {
            sleep_until(now + housekeeping_interval);
            continue;
        }
        if (current.source == PacingSource::Device) {
            if (device_done_generation != generation) {
                serve_device(generation, stop_requested, deadline, out, err, stats);
                device_done_generation = generation;
            } else {
                sleep_until(now + housekeeping_interval); // ended: wait for a new deployment
            }
            continue;
        }
        if (faulted) {
            if (stream_recoveries() == recoveries_at_fault) {
                sleep_until(now + housekeeping_interval);
                continue;
            }
            faulted = false;
            out << "runtime.execution=resumed\n";
            if (current.period_ns) {
                // Continue at the next grid slot; the slots missed while stopped are skipped.
                const auto elapsed = clock::utc_now_ns() - current.origin_utc_ns;
                const auto slot = current.rate ? first_grid_step_at(elapsed, *current.rate)
                                               : elapsed <= 0 ? 0 : (elapsed + *current.period_ns - 1) / *current.period_ns;
                if (slot > grid_index) {
                    const auto skipped = slot - grid_index;
                    out << "runtime.execution.grid_rebased skipped_steps=" << skipped << '\n';
                    ++grid_rebases_;
                    grid_index = slot;
                    current.grid_slot_offset += skipped;
                    std::lock_guard<std::mutex> lock(state_mutex_);
                    if (generation == pacing_generation_) pacing_.grid_slot_offset = current.grid_slot_offset;
                }
            }
            next_rate_step = steady::now();
        }

        std::int64_t lag = 0;
        if (current.period_ns) {
            const auto due = current.origin_utc_ns + (current.rate ? grid_offset_ns(grid_index, *current.rate)
                                                                  : grid_index * *current.period_ns);
            const auto utc = clock::utc_now_ns();
            if (utc < due) {
                sleep_until(now + std::chrono::nanoseconds(due - utc));
                continue;
            }
            lag = utc - due;
        } else if (current.source == PacingSource::Clock && definition_.execution.step_rate_hz > 0.0) {
            if (now < next_rate_step) {
                sleep_until(next_rate_step);
                continue;
            }
        } else if (current.source == PacingSource::Clock) {
            sleep_until(now + housekeeping_interval);
            continue;
        }

        try {
            set_stepping(true);
            const auto interrupted = [&] { return stop_requested.load() || activation_revision_.load() != revision; };
            const auto wake = std::min(wake_limit, deadline.value_or(steady::time_point::max()));
            if (!step_generation(generation, stats, current.source == PacingSource::Receive ? &pacing_input : nullptr,
                                 wake, interrupted)) continue;
        } catch (const std::exception& ex) {
            // A failed step (e.g. a stream fault): keep serving the control
            // plane so the fault can be inspected, and resume after a recovery.
            set_stepping(false);
            faulted = true;
            recoveries_at_fault = stream_recoveries();
            out << "runtime.execution.stopped=error\n";
            err << "runtime.execution.error=" << ex.what() << '\n';
            {
                // ADR-029: say when resuming after recovery cannot be exact.
                std::lock_guard<std::mutex> lock(state_mutex_);
                if (retry_generation_ != inexact_generation) { inexact_generation = retry_generation_; inexact_reported = 0; } // a new deployment
                if (retry_.inexact_faults > inexact_reported) {
                    inexact_reported = retry_.inexact_faults;
                    std::string elements;
                    for (const auto& id : retry_.last_elements) elements += (elements.empty() ? "" : ",") + id;
                    err << "runtime.execution.retry_inexact elements=" << elements << '\n';
                }
            }
            out.flush();
            continue;
        }
        if (current.period_ns) {
            ++grid_index;
            lag_ns_ = lag;
            if (lag > max_lag_ns_.load()) {
                max_lag_ns_ = lag;
            }
            if (lag > std::max<std::int64_t>(*current.period_ns, 50'000'000) && steady::now() - last_behind_report > std::chrono::seconds(1)) {
                err << "runtime.execution.behind lag_ms=" << lag / 1'000'000 << '\n';
                last_behind_report = steady::now();
            }
        } else if (current.source == PacingSource::Clock) {
            const auto period = std::chrono::duration_cast<steady::duration>(std::chrono::duration<double>(1.0 / definition_.execution.step_rate_hz));
            next_rate_step += period;
            // Falling further behind than this drops the backlog instead of bursting.
            if (steady::now() - next_rate_step > std::max<steady::duration>(period, std::chrono::milliseconds(100))) {
                next_rate_step = steady::now();
            }
        }
    }
    set_stepping(false);
    {
        std::lock_guard write(graph_write_mutex_);
        if (graph_.owned) graph_.owned->flush_outputs();
    }
    stats.elapsed_seconds = std::chrono::duration<double>(steady::now() - started).count();
    return stats;
}

void RuntimeService::serve_device(const std::uint64_t generation, const std::atomic<bool>& stop_requested,
                                  const std::optional<std::chrono::steady_clock::time_point> deadline, std::ostream& out,
                                  std::ostream& err, ServeStats& stats)
{
    hardware::LiveRun* live = nullptr;
    {
        std::lock_guard write(graph_write_mutex_);
        std::lock_guard<std::mutex> lock(graph_mutex_);
        if (generation != pacing_generation_ || !graph_.live) return;
        if (!graph_.live_started) {
            graph_.live_started = true;
            live = graph_.live.get(); // stays alive until destroyed on this thread (retired_live_)
        }
    }
    if (!live) {
        out << "runtime.execution=idle (device session ended; waiting for deployment)\n";
        return;
    }
    // The device steps the graph on this thread; housekeeping, a scheduled
    // activation, a new graph, the deadline and a stop end it from a watcher.
    std::stop_source stop;
    std::jthread watcher([&](const std::stop_token done) {
        while (!done.stop_requested()) {
            report_transport_errors(err);
            static_cast<void>(check_clock(err));
            bool replaced = false;
            {
                std::lock_guard<std::mutex> state(state_mutex_);
                replaced = generation != pacing_generation_;
            }
            const auto due = pending_activation_ns();
            if (stop_requested.load() || replaced || (deadline && std::chrono::steady_clock::now() >= *deadline) ||
                (due && clock::utc_now_ns() >= *due)) {
                stop.request_stop();
                return;
            }
            for (int i = 0; i < 10 && !done.stop_requested(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    });
    set_stepping(true);
    try {
        const auto description = live->prepare();
        out << "runtime.execution=device " << description << '\n';
        out.flush();
        if (publish_step_state_if_current(generation) && !stop.stop_requested()) {
            live->execute(std::numeric_limits<std::uint64_t>::max(), stop.get_token(), [&](std::uint64_t) {
                ++stats.steps;
                if (!publish_step_state_if_current(generation)) stop.request_stop();
            });
            live->runtime().flush_outputs();
            if (!stop.stop_requested()) out << "runtime.execution=device_ended\n";
        }
    } catch (const std::exception& ex) {
        out << "runtime.execution.stopped=error\n";
        err << "runtime.execution.error=" << ex.what() << '\n';
    }
    static_cast<void>(publish_step_state_if_current(generation));
    set_stepping(false);
    watcher.request_stop();
    watcher.join();
    out.flush();
}

// ---- node core, called directly (ADR-030) ----

void RuntimeService::deploy(const NodePart& part)
{
    auto staged = graph_host_->stage(part);
    graph_host_->activate(*staged, {});
}

void RuntimeService::set_live_run_factory(const hardware::CreateLiveRun factory,
                                          std::vector<std::filesystem::path> provider_libraries)
{
    live_run_factory_ = factory;
    provider_libraries_ = std::move(provider_libraries);
}

void RuntimeService::with_graph(const std::function<void(const NodeRuntime&)>& use) const
{
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!graph_) throw std::logic_error("No active graph.");
    use(*graph_.get());
}

void RuntimeService::destroy_retired_live()
{
    std::vector<std::unique_ptr<hardware::LiveRun>> retired;
    {
        std::lock_guard<std::mutex> lock(graph_mutex_);
        retired.swap(retired_live_);
    }
    retired.clear(); // on this thread, which ran them
}

void RuntimeService::set_serves_data(const bool serves)
{
    network_endpoint_->set_discard_production(!serves);
}

bool RuntimeService::device_paced() const
{
    std::lock_guard<std::mutex> lock(graph_mutex_);
    return static_cast<bool>(graph_.live);
}

void RuntimeService::release_graph()
{
    std::lock_guard write(graph_write_mutex_);
    ActiveGraph previous;
    {
        std::lock_guard<std::mutex> lock(graph_mutex_);
        previous = std::exchange(graph_, ActiveGraph{});
        std::lock_guard<std::mutex> state(state_mutex_);
        pacing_ = GraphPacing{};
        ++pacing_generation_;
        published_steps_ = 0;
    }
    previous = {};
    destroy_retired_live();
}

auto RuntimeService::run(const NodeRunOptions& options, const std::stop_token stop) -> NodeRunResult
{
    return *run_active_graph(options, stop, false);
}

auto RuntimeService::run_startup_simulation(const std::stop_token stop) -> std::optional<NodeRunResult>
{
    return run_active_graph({}, stop, true);
}

auto RuntimeService::run_active_graph(NodeRunOptions options, const std::stop_token stop, const bool startup_only)
    -> std::optional<NodeRunResult>
{
    NodeRunResult result;
    std::unique_lock write(graph_write_mutex_);
    std::unique_lock lock(graph_mutex_);
    if (startup_only) {
        if (!definition_.simulation.enabled || !graph_.startup_schema) return std::nullopt;
        options.max_steps = simulation_step_count();
    }
    if (!graph_) throw std::logic_error("RuntimeService::run() called without an active graph.");
    const auto generation = pacing_generation_;
    const auto limit = options.max_steps.value_or(std::numeric_limits<std::uint64_t>::max());
    result.device_paced = static_cast<bool>(graph_.live);
    if (limit == 0 || stop.stop_requested()) return result;
    if (graph_.live) {
        // Paced by the device: the live run steps the graph on this thread.
        // An activation retires the old run for destruction on its owner thread.
        if (graph_.live_started) throw std::logic_error("A device run requires a fresh deployment.");
        graph_.live_started = true;
        auto& live = *graph_.live;
        const auto started_at = live.runtime().step_count();
        lock.unlock();
        write.unlock();
        std::stop_source live_stop;
        std::stop_callback on_stop(stop, [&] { live_stop.request_stop(); });
        if (live_stop.stop_requested()) return result;
        const auto description = live.prepare(options.keep_sdr_active);
        if (options.log) options.log("device-paced run using " + description);
        if (!publish_step_state_if_current(generation) || live_stop.stop_requested()) return result;
        try {
            live.execute(limit, live_stop.get_token(), [&](const std::uint64_t completed) {
                if (!publish_step_state_if_current(generation)) {
                    live_stop.request_stop();
                    return;
                }
                if (options.committed) options.committed(live.runtime(), completed);
            });
        } catch (...) {
            static_cast<void>(publish_step_state_if_current(generation));
            throw;
        }
        live.runtime().flush_outputs();
        result.steps = live.runtime().step_count() - started_at;
        static_cast<void>(publish_step_state_if_current(generation));
        return result;
    }
    set_stepping(true);
    try {
        while (result.steps < limit && !stop.stop_requested()) {
            // Give graph inspectors and replacements a boundary even in a long
            // uninterrupted run with neither probes nor a pause request.
            constexpr std::uint64_t control_interval = 256;
            if (result.steps % control_interval == 0 ||
                (options.proceed && (!options.needs_proceed || options.needs_proceed()))) {
                // A pause allows readers and graph replacement.
                lock.unlock();
                write.unlock();
                const bool go = !options.proceed || options.proceed();
                write.lock();
                lock.lock();
                if (!go || stop.stop_requested() || generation != pacing_generation_) break;
            }
            try {
                graph_->step();
            } catch (...) {
                publish_step_state();
                throw;
            }
            publish_step_state();
            ++result.steps;
            if (options.committed) {
                const auto& committed = *graph_.get();
                lock.unlock();
                options.committed(committed, result.steps);
                lock.lock();
            }
        }
    } catch (...) {
        set_stepping(false);
        throw;
    }
    set_stepping(false);
    if (generation == pacing_generation_) graph_->flush_outputs();
    return result;
}

void RuntimeService::step() {
    static_cast<void>(apply_due_activation());
    std::lock_guard write(graph_write_mutex_);
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!graph_) {
        throw std::logic_error("RuntimeService::step() called before initialize_graph().");
    }
    try {
        graph_->step();
    } catch (...) {
        publish_step_state();
        throw;
    }
    publish_step_state();
}

std::uint64_t RuntimeService::step_count() const {
    // Published after every step: graph_mutex_ may be held by a waiting step.
    return published_steps_.load();
}

double RuntimeService::active_real_output(const std::string& element_id, const std::size_t port) const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!graph_) {
        throw std::logic_error("No active graph.");
    }
    return graph_->real_output_of(element_id, port);
}

void RuntimeService::set_stepping(const bool stepping) {
    stepping_.store(stepping);
}

const RuntimeSchemaDefinition& RuntimeService::schema() const {
    return definition_;
}

bool RuntimeService::has_simulation() const {
    return definition_.simulation.enabled;
}

std::uint64_t RuntimeService::simulation_step_count() const {
    const auto& simulation = definition_.simulation;
    if (!simulation.enabled || simulation.periods == 0 || simulation.sample_rate_hz == 0) return 0;
    if (!std::isfinite(simulation.frequency_hz) || simulation.frequency_hz <= 0.0)
        throw std::invalid_argument("Simulation frequency must be positive and finite.");

    auto rate = pacing().rate;
    if (!rate) rate = configured_model_time_rate(definition_);
    if (!rate) throw std::invalid_argument("Simulation needs a model-time rate.");
    const auto steps = std::round(static_cast<long double>(simulation.periods) * rate->numerator /
                                  (static_cast<long double>(simulation.frequency_hz) * rate->denominator));
    if (!std::isfinite(steps) || steps >= std::ldexp(1.0L, std::numeric_limits<std::uint64_t>::digits))
        throw std::invalid_argument("Simulation step count is out of range.");
    return static_cast<std::uint64_t>(steps);
}

std::vector<std::filesystem::path> RuntimeService::output_files() const {
    std::vector<std::filesystem::path> files;

    for (const auto& element : definition_.elements) {
        if (element.type == "RecordingSink" || element.type == "WavSink") {
            const auto params_it = element.params.find("file_path");
            if (params_it != element.params.end() && params_it->value().is_string()) {
                files.emplace_back(params_it->value().as_string().c_str());
            }
        }
    }

    return files;
}

s7::Schema RuntimeService::build_schema() const {
    auto schema = build_schema_from_definition(definition_);
    return std::move(*schema);
}

void RuntimeService::print_summary(std::ostream& out) const {
    const auto& identity = control_plane_->descriptor();
    out << "runtime.schema=" << definition_.name << '\n';
    out << "runtime.instance_uuid=" << runtime_instance_uuid_ << '\n';
    out << "runtime.state_dir=" << state_dir_.string() << '\n';
    out << "runtime.node_identity.source=" << (!identity.identity_certificate_file.empty() ? "certificate" : "persistent_storage") << '\n';
    if (!identity.identity_certificate_file.empty()) {
        out << "runtime.node_identity.certificate_file=" << identity.identity_certificate_file << '\n';
        out << "runtime.node_identity.certificate_common_name=" << identity.identity_certificate_common_name << '\n';
        out << "runtime.node_identity.certificate_fingerprint_sha256=" << identity.identity_certificate_fingerprint_sha256 << '\n';
    }
    out << "runtime.transport.backend=" << (network_endpoint_ ? network_endpoint_->backend_name() : std::string{"none"}) << '\n';
    out << "runtime.elements=" << definition_.elements.size() << '\n';
    out << "runtime.connections=" << definition_.connections.size() << '\n';
    out << "runtime.websocket.server.enabled=" << (definition_.server.enabled ? "true" : "false") << '\n';
    out << "runtime.websocket.server.port=" << definition_.server.port << '\n';
    out << "runtime.websocket.server.tls.enabled=" << (definition_.server.tls.enabled ? "true" : "false") << '\n';
    out << "runtime.websocket.server.tls.cert_file=" << definition_.server.tls.cert_file << '\n';
    out << "runtime.websocket.server.tls.ca_file=" << definition_.server.tls.ca_file << '\n';
    out << "runtime.websocket.data_server.enabled=" << (definition_.data_server.enabled ? "true" : "false") << '\n';
    if (definition_.data_server.enabled) {
        out << "runtime.websocket.data_server.security=" << definition_.data_server.security << '\n';
        out << "runtime.websocket.data_server.bind_address=" << definition_.data_server.bind_address << '\n';
        out << "runtime.websocket.data_server.port=" << definition_.data_server.port << '\n';
    }
    out << "runtime.websocket.client.enabled=" << (definition_.client.enabled ? "true" : "false") << '\n';
    out << "runtime.websocket.client.url=" << definition_.client.url << '\n';
    out << "runtime.websocket.client.tls.enabled=" << (definition_.client.tls.enabled ? "true" : "false") << '\n';
    out << "runtime.websocket.client.tls.cert_file=" << definition_.client.tls.cert_file << '\n';
    out << "runtime.websocket.client.tls.ca_file=" << definition_.client.tls.ca_file << '\n';
    out << "runtime.simulation.enabled=" << (definition_.simulation.enabled ? "true" : "false") << '\n';
    out << "runtime.simulation.periods=" << definition_.simulation.periods << '\n';
    out << "runtime.simulation.sample_rate_hz=" << definition_.simulation.sample_rate_hz << '\n';
    out << "runtime.simulation.frequency_hz=" << definition_.simulation.frequency_hz << '\n';
    out << "runtime.execution.step_rate_hz=" << definition_.execution.step_rate_hz << '\n';
}

void RuntimeService::set_clock_source(std::function<clock::SyncStatus()> source)
{
    clock_source_ = std::move(source);
}

auto RuntimeService::clock_sync() const -> clock::SyncStatus
{
    if (clock_source_) {
        return clock_source_();
    }
    if (definition_.clock.assume_synchronized) {
        return clock::SyncStatus{.synchronized = true, .max_error_ns = 0, .estimated_error_ns = 0, .source = "assumed"};
    }
    return clock::read_kernel_sync();
}

bool RuntimeService::check_clock(std::ostream& out, const bool force)
{
    const auto now = std::chrono::steady_clock::now();
    if (!force && clock_usable_ && now - clock_checked_ < std::chrono::seconds(1)) {
        return *clock_usable_;
    }
    clock_checked_ = now;
    const auto sync = clock_sync();
    const auto bound_ns = static_cast<std::int64_t>(definition_.clock.max_error_ms * 1e6);
    const bool usable = clock::usable(sync, bound_ns);
    if (clock_usable_ != usable) {
        const auto detail = "synchronized=" + std::string(sync.synchronized ? "true" : "false") +
                            " max_error_ns=" + std::to_string(sync.max_error_ns) + " bound_ns=" + std::to_string(bound_ns) +
                            " source=" + sync.source;
        out << "runtime.clock.usable=" << (usable ? "true " : "false ") << detail << '\n';
        if (clock_usable_ && !usable && network_endpoint_) {
            network_endpoint_->note_on_all_streams(stream::FaultCode::ClockUnsynchronized, detail);
        }
        if (network_endpoint_) {
            network_endpoint_->set_clock_usable(usable); // SEND_TIME only from a synchronized clock
        }
        clock_usable_ = usable;
    }
    return usable;
}

void RuntimeService::report_transport_errors(std::ostream& out) const {
    if (!network_endpoint_) {
        return;
    }
    for (const auto& error : network_endpoint_->take_transport_errors()) {
        out << "runtime.transport.error=" << error << '\n';
    }
}

void RuntimeService::report_transport_stats(std::ostream& out) const {
    if (!network_endpoint_) {
        return;
    }
    const auto stats = network_endpoint_->stats();
    out << "runtime.transport.data_connections=" << stats.data_connections << '\n'
        << "runtime.transport.control_connections=" << stats.control_connections << '\n'
        << "runtime.transport.connections_rejected=" << stats.connections_rejected << '\n'
        << "runtime.transport.messages_sent=" << stats.messages_sent << '\n'
        << "runtime.transport.messages_received=" << stats.messages_received << '\n'
        << "runtime.transport.malformed_messages=" << stats.malformed_messages << '\n';
    for (const auto& status : network_endpoint_->stream_statuses()) {
        out << "runtime.stream." << wire::to_string(status.stream_id) << '='
            << (status.role == transport::StreamRole::Producer ? "producer" : "consumer") << ' ' << signal_type_name(status.type)
            << " state=" << status.state << " fault=" << stream::to_string(status.fault) << " packets=" << status.packets
            << " next_sequence=" << status.next_sequence << '\n';
    }
}

const std::string& RuntimeService::runtime_instance_uuid() const {
    return runtime_instance_uuid_;
}

std::string RuntimeService::create_schema_instance_uuid() {
    return boost::uuids::to_string(boost::uuids::random_generator()());
}

auto RuntimeService::network_endpoint() const -> transport::RuntimeNetEndpointPtr {
    return network_endpoint_;
}

auto RuntimeService::handle_control_request_json(const transport::ControlPeer& peer, const std::string& request_json)
    -> std::string
{
    if (!control_plane_) {
        throw std::runtime_error("Control plane is not initialized.");
    }
    return control_plane_->handle_request_json(peer, request_json);
}

void RuntimeService::add_seed_peer(const std::string& endpoint)
{
    if (!control_plane_) {
        return;
    }
    control_plane_->add_seed_peer(endpoint);
}

std::uint16_t RuntimeService::start_websocket_server() const {
    if (!definition_.server.enabled) {
        return 0;
    }
    if (const auto beast_endpoint = std::dynamic_pointer_cast<s7::transport::BeastRuntimeNetEndpoint>(network_endpoint_)) {
        const auto& data = definition_.data_server;
        if (data.enabled) {
            const auto tls = data.security == "mtls" ? definition_.server.tls : transport::TlsConfig{};
            data_port_ = beast_endpoint->configure_data_server(data.port, tls, data.bind_address);
        }
        control_port_ = beast_endpoint->configure_server(definition_.server.port, definition_.server.tls, definition_.server.bind_address,
            data.enabled ? transport::ListenerChannels::Control : transport::ListenerChannels::Both);
        return control_port_;
    }
    return 0;
}

void RuntimeService::connect_websocket_client() const {
    if (!definition_.client.enabled) {
        return;
    }
    if (definition_.client.url.empty()) {
        throw std::invalid_argument("WebSocket client is enabled but URL is empty.");
    }
    // The S7 CA alone does not say which node answers: any node's certificate
    // is valid. A secure client therefore names the node it expects.
    if (transport::parse_ws_url(definition_.client.url).secure && definition_.client.node_uuid.empty()) {
        throw std::invalid_argument("A wss:// WebSocket client needs 'websocket.client.node_uuid': the node whose certificate "
                                    "the server must present.");
    }
    if (const auto beast_endpoint = std::dynamic_pointer_cast<s7::transport::BeastRuntimeNetEndpoint>(network_endpoint_)) {
        beast_endpoint->configure_client(definition_.client.url, definition_.client.tls, !definition_.data_server.enabled,
                                         definition_.client.node_uuid);
    }
}

StepLoopStats run_step_loop(const std::function<void()>& step,
                            const double step_rate_hz,
                            const std::atomic<bool>& stop_requested,
                            const std::optional<std::chrono::steady_clock::time_point> deadline,
                            const std::function<void()>& housekeeping)
{
    if (!std::isfinite(step_rate_hz) || step_rate_hz <= 0.0) {
        throw std::invalid_argument("Step loop requires a positive step rate.");
    }

    using clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(1.0 / step_rate_hz));
    // Longest single sleep, so that a stop request is noticed promptly at low rates.
    constexpr auto max_sleep = std::chrono::milliseconds(50);
    // When the loop falls further behind than this, it drops the backlog instead of bursting.
    const auto max_lag = std::max<clock::duration>(period, std::chrono::milliseconds(100));

    constexpr auto housekeeping_interval = std::chrono::milliseconds(100);

    StepLoopStats stats;
    const auto started = clock::now();
    auto next_step = started;
    auto next_housekeeping = started + housekeeping_interval;
    while (true) {
        if (housekeeping && clock::now() >= next_housekeeping) {
            housekeeping();
            next_housekeeping = clock::now() + housekeeping_interval;
        }
        if (stop_requested.load()) {
            stats.stop_reason = StepLoopStats::StopReason::StopRequested;
            break;
        }
        const auto now = clock::now();
        if (deadline && now >= *deadline) {
            stats.stop_reason = StepLoopStats::StopReason::Deadline;
            break;
        }
        if (now < next_step) {
            auto wake = std::min(next_step, now + max_sleep);
            if (deadline) {
                wake = std::min(wake, *deadline);
            }
            std::this_thread::sleep_until(wake);
            continue;
        }

        step();
        ++stats.steps;
        next_step += period;
        if (clock::now() - next_step > max_lag) {
            next_step = clock::now();
        }
    }

    stats.elapsed_seconds = std::chrono::duration<double>(clock::now() - started).count();
    return stats;
}

} // namespace s7
