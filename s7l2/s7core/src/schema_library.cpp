// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/schema_library.hpp"
#include "s7/metadata_json.hpp"
#include "s7/signal_values.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <type_traits>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include <string_view>

#include <zlib.h>
#include "s7/json_parse.hpp"

namespace s7 {
namespace {

auto expect_object(const boost::json::value& value, std::string_view field) -> const boost::json::object&
{
    if (!value.is_object()) {
        throw std::invalid_argument("Expected object in field '" + std::string(field) + "'.");
    }
    return value.as_object();
}

// The largest element library read, before or after decompression: a hostile
// library (a small .gz that inflates without bound) must not exhaust memory
// (SECURITY_TODO S6). The bundled libraries are a few hundred KiB.
constexpr std::size_t kMaxLibraryBytes = 64 * 1024 * 1024;

[[noreturn]] void library_too_large(const std::filesystem::path& file_path)
{
    throw std::runtime_error("Element library '" + file_path.string() + "' is larger than " +
                             std::to_string(kMaxLibraryBytes / (1024 * 1024)) + " MiB" +
                             (file_path.extension() == ".gz" ? " when decompressed." : "."));
}

auto read_file_contents(const std::filesystem::path& file_path) -> std::string
{
    if (file_path.extension() != ".gz") {
        std::ifstream in(file_path, std::ios::binary);
        if (!in) {
            throw std::runtime_error("Could not open element library file: '" + file_path.string() + "'.");
        }
        std::error_code size_error;
        if (const auto size = std::filesystem::file_size(file_path, size_error); !size_error && size > kMaxLibraryBytes) {
            library_too_large(file_path);
        }

        std::ostringstream buffer;
        buffer << in.rdbuf();
        if (buffer.view().size() > kMaxLibraryBytes) library_too_large(file_path);
        return buffer.str();
    }

    const auto path_string = file_path.string();
    std::unique_ptr<std::remove_pointer_t<gzFile>, decltype(&gzclose)> file(
        gzopen(path_string.c_str(), "rb"), &gzclose);
    if (!file) {
        throw std::runtime_error("Could not open compressed element library file: '" + file_path.string() + "'.");
    }

    std::string output;
    char chunk[8192];
    while (true) {
        const int bytes_read = gzread(file.get(), chunk, static_cast<unsigned int>(sizeof(chunk)));
        if (bytes_read > 0) {
            if (output.size() + static_cast<std::size_t>(bytes_read) > kMaxLibraryBytes) library_too_large(file_path);
            output.append(chunk, static_cast<std::size_t>(bytes_read));
            continue;
        }
        if (bytes_read == 0) {
            break;
        }

        int error_code = Z_OK;
        const char* error_message = gzerror(file.get(), &error_code);
        throw std::runtime_error(
            std::string{"Could not read compressed element library file '"} + file_path.string() + "': " +
            (error_message ? error_message : "unknown zlib error"));
    }

    if (gzclose(file.release()) != Z_OK) {
        throw std::runtime_error("Could not close compressed element library: " + file_path.string());
    }
    return output;
}

auto expect_array(const boost::json::object& object, std::string_view field) -> const boost::json::array&
{
    const auto it = object.find(field);
    if (it == object.end() || !it->value().is_array()) {
        throw std::invalid_argument("Expected array field '" + std::string(field) + "'.");
    }
    return it->value().as_array();
}

auto optional_object(const boost::json::object& object, std::string_view field) -> const boost::json::object*
{
    const auto it = object.find(field);
    if (it == object.end() || !it->value().is_object()) {
        return nullptr;
    }
    return &it->value().as_object();
}

auto string_value(const boost::json::object& object,
                  std::string_view field,
                  const std::string& fallback = {}) -> std::string
{
    const auto it = object.find(field);
    if (it == object.end()) {
        return fallback;
    }
    if (!it->value().is_string()) {
        throw std::invalid_argument("Expected string field '" + std::string(field) + "'.");
    }
    return std::string(it->value().as_string());
}

auto non_negative_index(const boost::json::object& object, std::string_view field) -> std::size_t
{
    const auto it = object.find(field);
    if (it == object.end()) {
        return 0;
    }
    if (it->value().is_uint64()) {
        return static_cast<std::size_t>(it->value().as_uint64());
    }
    if (it->value().is_int64() && it->value().as_int64() >= 0) {
        return static_cast<std::size_t>(it->value().as_int64());
    }
    throw std::invalid_argument("Expected non-negative integer field '" + std::string(field) + "'.");
}

bool has_real_precision(const boost::json::object& schema)
{
    const auto* precision = schema.if_contains("real_precision");
    if (!precision) return false;
    if (!precision->is_bool()) throw std::invalid_argument("'real_precision' must be a boolean.");
    return precision->as_bool();
}

void set_fixed_value(Schema::ExposedPort& port, const boost::json::value& json)
{
    const std::string what = "Fixed value for exposed input '" + port.name + "'";
    if (port.array || (port.type != SignalType::F64 && port.type != SignalType::F128))
        throw std::invalid_argument(what + " requires a scalar real port.");
    if (port.type == SignalType::F128) {
        const auto value = signal_value_from_json<SignalType::F128>(json, what);
        if (port.positive_fixed_value && value <= 0) throw std::invalid_argument(what + " must be positive.");
        port.fixed_value = value;
    } else {
        const auto value = signal_value_from_json<SignalType::F64>(json, what);
        if (port.positive_fixed_value && value <= 0) throw std::invalid_argument(what + " must be positive.");
        port.fixed_value = value;
    }
}

} // namespace

std::vector<Schema::ExposedPort> parse_exposed_ports(const boost::json::object& root, const std::string_view field,
                                                   const SignalType precision)
{
    std::vector<Schema::ExposedPort> bindings;
    const auto it = root.find(field);
    if (it == root.end()) {
        return bindings;
    }
    if (!it->value().is_array()) {
        throw std::invalid_argument("Expected array field '" + std::string(field) + "'.");
    }

    for (const auto& item : it->value().as_array()) {
        const auto& binding_object = expect_object(item, field);
        Schema::ExposedPort binding;
        binding.name = string_value(binding_object, "name");
        for (const auto& member : binding_object) {
            const std::string_view key = member.key();
            if (key != "name" && key != "type" && key != "element" && key != "port" &&
                key != "shape" && key != "packet" && key != "description" && key != "fixed_value") {
                throw std::invalid_argument("Unknown exposed port field '" + std::string(key) + "'.");
            }
        }
        if (binding_object.contains("shape") && !binding_object.contains("type")) {
            throw std::invalid_argument("Exposed array port '" + binding.name + "' requires a fixed numeric type.");
        }
        binding.type = parse_signal_type(string_value(binding_object, "type", "F64"));
        binding.element = string_value(binding_object, "element");
        if (binding.name.empty() || binding.element.empty()) {
            throw std::invalid_argument("Exposed port in '" + std::string(field) + "' requires a name and an element.");
        }
        binding.port = non_negative_index(binding_object, "port");
        binding.array = parse_port_array(binding_object, binding.type, std::string(field) + "." + binding.name);
        if (has_real_precision(root) && !binding.array && binding.type == SignalType::F64) binding.type = precision;
        binding.description = string_value(binding_object, "description");
        if (const auto* fixed = binding_object.if_contains("fixed_value")) {
            const auto& settings = expect_object(*fixed, "fixed_value");
            const auto* initial = settings.if_contains("default");
            const auto* positive = settings.if_contains("positive");
            if (field != "exposed_inputs" || !initial || (positive && !positive->is_bool()) ||
                settings.size() != (positive ? 2u : 1u)) {
                throw std::invalid_argument("Invalid fixed value for exposed input '" + binding.name + "'.");
            }
            binding.positive_fixed_value = positive && positive->as_bool();
            set_fixed_value(binding, *initial);
        }
        bindings.push_back(std::move(binding));
    }

    return bindings;
}

namespace {

void add_port_specs(ElementMetadata& metadata, const std::vector<Schema::ExposedPort>& bindings, bool output,
                    bool real_precision)
{
    auto& ports = output ? metadata.output_ports : metadata.input_ports;
    ports.reserve(bindings.size());

    for (const auto& binding : bindings) {
        PortSpec port;
        port.name = binding.name;
        port.description = binding.description.empty() ? (output ? "Exposed output" : "Exposed input") : binding.description;
        port.type = binding.type;
        port.array = binding.array;
        port.optional = binding.fixed_value.has_value();
        if (real_precision && !port.array && port.type == SignalType::F64) port.type_rule = "T";
        if (binding.fixed_value) {
            if (real_precision && binding.name == "type")
                throw std::invalid_argument("The exposed input setting 'type' conflicts with the schema precision parameter.");
            const bool typed = !port.type_rule.empty() || binding.type == SignalType::F128;
            const auto initial = std::visit([](auto value) -> boost::json::value {
                if constexpr (std::is_same_v<decltype(value), float128_t>) return boost::json::value(format_binary128(value));
                else return value;
            }, *binding.fixed_value);
            ParameterSpec parameter{binding.name, typed ? "value" : "real", port.description, initial, {}, {}, {}};
            if (binding.positive_fixed_value && !typed) parameter.min_value = std::numeric_limits<double>::denorm_min();
            metadata.parameters.push_back(std::move(parameter));
        }
        ports.push_back(std::move(port));
    }

}

} // namespace

void describe_schema_ports(ElementMetadata& metadata, const boost::json::object& schema)
{
    metadata.input_ports.clear();
    metadata.output_ports.clear();
    metadata.parameters.clear();
    metadata.type_variables.clear();
    const bool real_precision = has_real_precision(schema);
    if (real_precision) {
        metadata.parameters.push_back({"type", "enum", "Precision of the schema's real signal ports",
                                       "F64", {}, {}, {"F64", "F128"}});
        metadata.type_variables.push_back({"T", {SignalType::F64, SignalType::F128}, "type"});
    }
    add_port_specs(metadata, parse_exposed_ports(schema, "exposed_inputs"), false, real_precision);
    add_port_specs(metadata, parse_exposed_ports(schema, "exposed_outputs"), true, real_precision);
}

namespace {

void add_schema_element(Schema& schema, const std::string& id, const std::string& type,
                        const boost::json::object& params, const boost::json::value& nested_schema,
                        const ElementRegistry& registry, std::optional<Rate> model_rate);

auto build_schema_from_object(const boost::json::object& root, const ElementRegistry& registry,
                              const boost::json::object& settings = {}, std::optional<Rate> model_rate = {}) -> Schema
{
    const auto name = string_value(root, "name", "schema");
    Schema schema{name};
    const auto precision = has_real_precision(root) && settings.contains("type")
        ? parse_signal_type(std::string_view(settings.at("type").as_string())) : SignalType::F64;
    const auto* wide_parameters = precision == SignalType::F128 ? optional_object(root, "f128_parameters") : nullptr;
    if (const auto* order = root.if_contains("causal_order")) {
        if (!order->is_array()) throw std::invalid_argument("'causal_order' must be an array of element IDs.");
        std::vector<std::string> ids;
        for (const auto& id : order->as_array()) {
            if (!id.is_string()) throw std::invalid_argument("'causal_order' must contain only element IDs.");
            ids.emplace_back(id.as_string());
        }
        schema.set_causal_order(std::move(ids));
    }
    // "dt": 0.001 seeds every element with no rate of its own
    // (doc/S7_Sample_Rate_Model.md), the same field name/meaning as the
    // runtime's own schema JSON (s7runtime/src/runtime_service.cpp).
    if (model_rate) {
        schema.set_rate(*model_rate);
    } else if (const auto* dt = root.if_contains("dt")) {
        if (!dt->is_number()) {
            throw std::invalid_argument("'dt' must be a positive number of seconds.");
        }
        schema.set_rate(Rate::from_seconds(dt->to_number<double>()));
    }

    const auto& elements = expect_array(root, "elements");
    for (const auto& element_value : elements) {
        const auto& element = expect_object(element_value, "element");
        const auto id = string_value(element, "id");
        const auto type = string_value(element, "type", "Element");
        const auto params_it = element.find("params");
        if (params_it != element.end() && !params_it->value().is_object()) {
            throw std::invalid_argument("Expected object field 'params' in schema library element '" + id + "'.");
        }
        auto params = params_it != element.end()
            ? params_it->value().as_object()
            : boost::json::object{};
        if (wide_parameters) {
            if (const auto* overrides = optional_object(*wide_parameters, id)) {
                for (const auto& [key, value] : *overrides) params[key] = value;
            }
        }
        const auto* nested_schema = optional_object(element, "schema");
        add_schema_element(schema, id, type, params,
                           nested_schema ? boost::json::value(*nested_schema) : boost::json::value(), registry, model_rate);
    }

    static const boost::json::array no_connections;
    const auto* listed = root.if_contains("connections");
    const auto& connections = listed ? expect_array(root, "connections") : no_connections;
    for (const auto& connection_value : connections) {
        const auto& connection = expect_object(connection_value, "connection");
        schema.connect(string_value(connection, "from_element"),
                       non_negative_index(connection, "from_port"),
                       string_value(connection, "to_element"),
                       non_negative_index(connection, "to_port"));
    }

    for (auto& port : parse_exposed_ports(root, "exposed_inputs", precision)) {
        if (port.fixed_value) {
            if (const auto* setting = settings.if_contains(port.name)) set_fixed_value(port, *setting);
        }
        schema.expose_input(std::move(port));
    }
    for (auto& port : parse_exposed_ports(root, "exposed_outputs", precision)) {
        schema.expose_output(std::move(port));
    }

    return schema;
}

auto library_element_metadata(const SchemaLibraryDefinition& library,
                              const SchemaLibraryElementDefinition& element) -> ElementMetadata
{
    const auto& schema_root = expect_object(element.schema, "schema");

    ElementMetadata metadata;
    metadata.type_name = element.type_name;
    metadata.display_name = element.display_name.empty() ? element.type_name : element.display_name;
    metadata.description = element.description;
    metadata.category = element.category;
    metadata.version = element.version.empty() ? "1.0.0" : element.version;
    metadata.visual = {"box", "#7E57C2", 120, 60, ""};
    metadata.schema_definition = element.schema;
    describe_schema_ports(metadata, schema_root);
    metadata.tags = {"schema-library"};
    metadata.library = library.name;
    return metadata;
}

// Element types a schema definition instantiates by name. An element with an
// inline "schema" is built from that schema, so only its contents count.
void collect_referenced_types(const boost::json::object& schema, std::vector<std::string>& types)
{
    const auto* elements = schema.if_contains("elements");
    if (!elements || !elements->is_array()) return;
    for (const auto& value : elements->as_array()) {
        if (!value.is_object()) continue;
        const auto& element = value.as_object();
        if (const auto* nested = element.if_contains("schema"); nested && nested->is_object()) {
            collect_referenced_types(nested->as_object(), types);
        } else if (const auto* type = element.if_contains("type"); type && type->is_string()) {
            types.emplace_back(type->as_string());
        }
    }
}

// A library element whose schema contains itself, directly or through other
// schema-backed types (in this library or already registered), would build
// without end when instantiated. Iterative DFS, so a long chain of library
// types cannot exhaust the stack.
void reject_recursive_library_types(const SchemaLibraryDefinition& definition, const ElementRegistry& registry)
{
    std::unordered_map<std::string, const boost::json::value*> schemas;
    for (const auto& element : definition.elements) schemas.emplace(element.type_name, &element.schema);
    const auto schema_of = [&](const std::string& type) -> const boost::json::value* {
        if (const auto it = schemas.find(type); it != schemas.end()) return it->second;
        const auto* descriptor = registry.find(type);
        return descriptor && descriptor->metadata().schema_definition ? &*descriptor->metadata().schema_definition : nullptr;
    };

    enum class Mark : std::uint8_t { Visiting, Done };
    std::unordered_map<std::string, Mark> marks;
    struct Frame {
        std::string type;
        std::vector<std::string> used;
        std::size_t next{};
    };
    for (const auto& root : definition.elements) {
        if (marks.contains(root.type_name)) continue;
        std::vector<Frame> stack;
        const auto enter = [&](const std::string& type) {
            marks[type] = Mark::Visiting;
            Frame frame{type, {}, 0};
            if (const auto* schema = schema_of(type); schema && schema->is_object())
                collect_referenced_types(schema->as_object(), frame.used);
            stack.push_back(std::move(frame));
        };
        enter(root.type_name);
        while (!stack.empty()) {
            auto& frame = stack.back();
            if (frame.next == frame.used.size()) {
                marks[frame.type] = Mark::Done;
                stack.pop_back();
                continue;
            }
            const auto used = frame.used[frame.next++];
            const auto it = marks.find(used);
            if (it == marks.end()) {
                enter(used);
            } else if (it->second == Mark::Visiting) {
                std::string cycle;
                bool inCycle = false;
                for (const auto& open : stack) {
                    inCycle = inCycle || open.type == used;
                    if (inCycle) cycle += open.type + " -> ";
                }
                throw std::invalid_argument("Schema library element '" + used + "' contains itself: " + cycle + used + ".");
            }
        }
    }
}

} // namespace

bool configure_schema_discretization(boost::json::value& schema, const double dt, const ElementRegistry& registry)
{
    (void)Rate::from_seconds(dt);
    if (!schema.is_object()) throw std::invalid_argument("Expected a schema object for discretization.");
    auto& root=schema.as_object();
    root["dt"]=dt;
    auto* elements=root.if_contains("elements");
    if (!elements || !elements->is_array()) throw std::invalid_argument("Expected schema elements array for discretization.");
    for (auto& value : elements->as_array()) {
        auto& element=value.as_object();
        const auto* type=element.if_contains("type");
        const auto* descriptor=type && type->is_string() ? registry.find(std::string(type->as_string())) : nullptr;
        if (!element.if_contains("schema") && descriptor && descriptor->metadata().schema_definition)
            element["schema"]=*descriptor->metadata().schema_definition;
        if (auto* nested=element.if_contains("schema"); nested && nested->is_object())
            configure_schema_discretization(*nested,dt,registry);
        // Element dt/sample_rate_hz parameters are not rewritten: rate-following
        // elements take the rate seeded here (doc/S7_Sample_Rate_Model.md section 8).
    }
    return true;
}

bool record_design_rates(boost::json::value& schema, const double dt, const ElementRegistry& registry)
{
    if (!schema.is_object()) return false;
    auto& root = schema.as_object();
    double rate_dt = dt;
    if (const auto* own = root.if_contains("dt"); own && own->is_number()) rate_dt = own->to_number<double>();
    auto* elements = root.if_contains("elements");
    if (!elements || !elements->is_array()) return false;
    bool recorded = false;
    for (auto& value : elements->as_array()) {
        if (!value.is_object()) continue;
        auto& element = value.as_object();
        if (auto* nested = element.if_contains("schema"); nested && nested->is_object()) {
            recorded = record_design_rates(*nested, rate_dt, registry) || recorded;
            continue;
        }
        const auto* type = element.if_contains("type");
        const auto* descriptor = type && type->is_string() ? registry.find(std::string(type->as_string())) : nullptr;
        if (!descriptor || !(rate_dt > 0) || !std::isfinite(rate_dt)) continue;
        const auto& parameters = descriptor->metadata().parameters;
        if (std::none_of(parameters.begin(), parameters.end(), [](const ParameterSpec& p) { return p.name == "design_rate_hz"; }))
            continue;
        if (!element.if_contains("params") || !element["params"].is_object()) element["params"] = boost::json::object{};
        auto& params = element["params"].as_object();
        if (const auto* existing = params.if_contains("design_rate_hz"); existing && !existing->is_null()) continue;
        params["design_rate_hz"] = Rate::from_seconds(rate_dt).to_hz();
        recorded = true;
    }
    return recorded;
}

auto SchemaLibraryDefinition::to_json() const -> boost::json::value
{
    boost::json::object root;
    root["document_kind"] = "s7.element_library";
    root["name"] = name;
    root["elements"] = boost::json::array{};

    auto& elements_array = root["elements"].as_array();
    for (const auto& element : elements) {
        boost::json::object element_object;
        element_object["type_name"] = element.type_name;
        element_object["display_name"] = element.display_name;
        element_object["description"] = element.description;
        element_object["category"] = element.category;
        element_object["version"] = element.version;
        element_object["schema"] = element.schema;
        elements_array.push_back(std::move(element_object));
    }

    return root;
}

auto SchemaLibraryLoader::load_from_file(const std::filesystem::path& file_path) -> SchemaLibraryDefinition
{
    const auto contents = read_file_contents(file_path);
    boost::system::error_code ec;
    const auto parsed = s7::parse_json(contents, ec);
    if (ec) {
        throw std::runtime_error("JSON parsing failed for element library '" + file_path.string() + "': " + ec.message());
    }

    return load_from_json(parsed);
}

auto SchemaLibraryLoader::load_from_json(const boost::json::value& json_value) -> SchemaLibraryDefinition
{
    const auto& root = expect_object(json_value, "root");
    const auto kind = string_value(root, "document_kind");
    if (kind != "s7.element_library") {
        throw std::invalid_argument("JSON document is not an element library.");
    }

    SchemaLibraryDefinition library;
    library.name = string_value(root, "name", "element_library");

    const auto& elements = expect_array(root, "elements");
    int fallback_index = 0;
    for (const auto& element_value : elements) {
        const auto& element = expect_object(element_value, "library element");
        SchemaLibraryElementDefinition definition;
        definition.type_name = string_value(element, "type_name");
        if (definition.type_name.empty()) {
            definition.type_name = string_value(element, "id");
        }
        if (definition.type_name.empty()) {
            definition.type_name = string_value(element, "name");
        }
        if (definition.type_name.empty()) {
            definition.type_name = "library_element_" + std::to_string(fallback_index++);
        }
        definition.display_name = string_value(element, "display_name", definition.type_name);
        definition.description = string_value(element, "description");
        definition.category = string_value(element, "category");
        definition.version = string_value(element, "version", "1.0.0");

        const auto* schema = optional_object(element, "schema");
        if (!schema) {
            throw std::invalid_argument("Library element '" + definition.type_name + "' is missing a schema definition.");
        }
        definition.schema = boost::json::value(*schema);
        library.elements.push_back(std::move(definition));
    }

    return library;
}

void SchemaLibraryLoader::register_library(const SchemaLibraryDefinition& definition, ElementRegistry& registry)
{
    std::unordered_set<std::string> seen;
    seen.reserve(definition.elements.size());

    for (const auto& element : definition.elements) {
        if (!seen.insert(element.type_name).second) {
            throw std::invalid_argument("Duplicate schema library element type: '" + element.type_name + "'.");
        }
        if (registry.find(element.type_name)) {
            throw std::invalid_argument("Element type already registered: '" + element.type_name + "'.");
        }
    }
    reject_recursive_library_types(definition, registry);

    std::vector<ElementDescriptor> descriptors;
    descriptors.reserve(definition.elements.size());
    for (const auto& element : definition.elements) {
        const auto metadata = library_element_metadata(definition, element);
        const auto schema_definition = element.schema;
        descriptors.emplace_back(
            element.type_name,
            [schema_definition, &registry](const ElementCreationContext& context) {
                auto schema = build_schema_from_object(schema_definition.as_object(), registry, context.params);
                return std::make_unique<Schema>(std::move(schema));
            },
            metadata);
    }
    for (const auto& descriptor : descriptors) registry.register_element(descriptor);
}

void SchemaLibraryLoader::register_library_file(const std::filesystem::path& file_path, ElementRegistry& registry)
{
    register_library(load_from_file(file_path), registry);
}

namespace {

void add_schema_element(Schema& schema, const std::string& id, const std::string& type,
                        const boost::json::object& params, const boost::json::value& nested_schema,
                        const ElementRegistry& registry, std::optional<Rate> model_rate)
{
    if (nested_schema.is_object()) {
        schema.add_element(id, [nested_schema, id, type, params, &registry, model_rate] {
            const auto& root = nested_schema.as_object();
            ElementMetadata metadata;
            metadata.type_name = type;
            describe_schema_ports(metadata, root);
            const auto settings = metadata.parameters.empty() ? boost::json::object{} : checked_params(id, metadata, params);
            return std::make_unique<Schema>(build_schema_from_object(root, registry, settings, model_rate));
        });
        return;
    }
    const auto* descriptor = registry.find(type);
    if (!descriptor) {
        throw std::invalid_argument("Unsupported element type: '" + type + "' (element '" + id + "').");
    }
    if (model_rate && descriptor->metadata().schema_definition) {
        add_schema_element(schema, id, type, params, *descriptor->metadata().schema_definition, registry, model_rate);
        return;
    }
    schema.add_element(make_element_spec(id, *descriptor, params));
}

} // namespace

void SchemaLibraryLoader::add_element(Schema& schema, const std::string& id, const std::string& type,
                                      const boost::json::object& params, const boost::json::value& nested_schema,
                                      const ElementRegistry& registry)
{
    add_schema_element(schema, id, type, params, nested_schema, registry, std::nullopt);
}

boost::json::object schema_document_payload(boost::json::object document)
{
    const auto* kind = document.if_contains("document_kind");
    if (!kind || *kind != "s7.diagram") return document;
    auto schema = std::move(document.at("schema").as_object());
    if (const auto* dt = document.if_contains("dt"); dt && !dt->is_null()) schema["dt"] = *dt;
    return schema;
}

auto SchemaLibraryLoader::build_schema(const boost::json::value& schema_json, const ElementRegistry& registry) -> Schema
{
    if (!schema_json.is_object()) {
        throw std::invalid_argument("Schema root must be a JSON object.");
    }

    return build_schema_from_object(schema_json.as_object(), registry);
}

auto SchemaLibraryLoader::build_schema(const boost::json::value& schema_json, Rate model_rate,
                                      const ElementRegistry& registry) -> Schema
{
    if (!schema_json.is_object()) throw std::invalid_argument("Schema root must be a JSON object.");
    return build_schema_from_object(schema_json.as_object(), registry, {}, model_rate);
}

} // namespace s7





