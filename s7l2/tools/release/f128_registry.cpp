// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <s7/builtin_element_registry.hpp>
#include <s7/element_registry.hpp>
#include <s7/io.hpp>
#include <s7/net.hpp>

#include <boost/json.hpp>
#include <algorithm>
#include <iostream>
#include <string_view>

namespace {
using boost::json::array;
using boost::json::object;

array ports(const std::vector<s7::PortSpec>& specs)
{
    array result;
    for (const auto& port : specs) {
        object entry{{"name", port.name}, {"type", port.type_rule.empty() ? s7::signal_type_name(port.type) : port.type_rule}};
        if (port.optional) entry["optional"] = true;
        if (port.array) {
            array extents;
            for (auto extent : port.array->extents()) extents.push_back(extent);
            entry["extents"] = std::move(extents);
            if (port.array->mjpeg()) entry["encoding"] = "mjpeg";
        }
        result.push_back(std::move(entry));
    }
    return result;
}

object variadic(const s7::VariadicInputSpec& spec)
{
    return {{"port", spec.port_name_template}, {"min", spec.min_count}, {"max", spec.max_count},
            {"type", spec.type_rule.empty() ? s7::signal_type_name(spec.signal_type) : spec.type_rule},
            {"count_parameter", spec.count_parameter}};
}

array actual_ports(std::span<const s7::Port> specs)
{
    array result;
    for (const auto& port : specs) {
        object entry{{"name", port.name}, {"type", s7::signal_type_name(port.type)}};
        if (port.array_descriptor) {
            array extents;
            for (auto extent : port.array_descriptor->extents()) extents.push_back(extent);
            entry["extents"] = std::move(extents);
        }
        result.push_back(std::move(entry));
    }
    return result;
}

// Array port metadata includes a preview shape, not the configured ports.
// Construct small specimens to check the wide factory and its actual ports.
object array_specimens(const s7::ElementDescriptor& descriptor)
{
    object trials;
    const auto& metadata = descriptor.metadata();
    const auto name = std::string_view(metadata.type_name);
    if (!name.starts_with("Vector") && name != "PackVector" && name != "UnpackVector"
        && name != "NetArraySink" && name != "NetArraySource") return trials;
    const auto has_parameter = [&metadata](std::string_view name) {
        return std::ranges::any_of(metadata.parameters, [name](const auto& spec) { return spec.name == name; });
    };
    if (has_parameter("type")) {
        for (const auto width : {"F128", "C128"}) {
            object parameters{{"type", width}};
            if (has_parameter("stream_id")) parameters["stream_id"] = "00000000-0000-0000-0000-000000000001";
            if (has_parameter("shape")) parameters["shape"] = array{3};
            if (has_parameter("components")) parameters["components"] = 3;
            if (has_parameter("values")) parameters["values"] = array{0, 0, 0};
            const auto checked = s7::checked_params(metadata.type_name, metadata, parameters);
            const auto element = descriptor.create({metadata, checked, {}});
            trials[width] = object{{"inputs", actual_ports(element->input_ports())}, {"outputs", actual_ports(element->output_ports())}};
        }
    }
    return trials;
}

// Take the differences after startup registrations. Optional plugins use a
// separate registration path and are outside this core inventory.
void add_group(object& inventory, const s7::ElementRegistry& registry, std::string_view module, std::size_t first)
{
    const auto& entries = registry.all_descriptors();
    for (std::size_t index = first; index < entries.size(); ++index) {
        const auto& descriptor = entries[index];
        const auto& metadata = descriptor.metadata();
        object entry{{"module", module},
                     {"construction", metadata.schema_definition ? "schema" :
                         descriptor.executable_array_factory() ? "array factory" : "factory"},
                     {"inputs", ports(metadata.input_ports)}, {"outputs", ports(metadata.output_ports)}};
        if (metadata.schema_definition) entry["library"] = metadata.library;
        object variables;
        for (const auto& spec : metadata.type_variables) {
            array allowed;
            for (auto type : spec.allowed) allowed.emplace_back(s7::signal_type_name(type));
            object variable{{"pin", spec.pin_parameter}, {"allowed", std::move(allowed)}};
            if (!spec.defaults_to.empty()) variable["defaults_to"] = spec.defaults_to;
            variables[spec.name] = std::move(variable);
        }
        entry["type_variables"] = std::move(variables);
        object parameters;
        for (const auto& spec : metadata.parameters) {
            object parameter{{"type", spec.type}};
            if (!spec.default_value.is_null()) parameter["default"] = spec.default_value;
            if (spec.required) parameter["required"] = true;
            if (!spec.enum_values.empty()) {
                array modes;
                for (const auto& value : spec.enum_values) modes.emplace_back(value);
                parameter["options"] = std::move(modes);
            }
            parameters[spec.name] = std::move(parameter);
        }
        entry["parameters"] = std::move(parameters);
        if (metadata.variadic_inputs.enabled) entry["variadic_inputs"] = variadic(metadata.variadic_inputs);
        if (metadata.variadic_outputs.enabled) entry["variadic_outputs"] = variadic(metadata.variadic_outputs);
        if (descriptor.executable_array_factory()) {
            auto trials = array_specimens(descriptor);
            if (!trials.empty()) entry["wide_array_specimens"] = std::move(trials);
        }
        inventory[descriptor.type_name()] = std::move(entry);
    }
}
} // namespace

int main()
{
    auto& registry = s7::ElementRegistry::instance();
    object inventory;
    s7::register_builtin_elements(registry);
    add_group(inventory, registry, "s7core", 0);
    const auto core = registry.element_count();
    s7::register_io_elements(registry);
    add_group(inventory, registry, "s7io", core);
    const auto core_and_io = registry.element_count();
    s7::register_net_elements(registry);
    add_group(inventory, registry, "s7net", core_and_io);
    std::cout << boost::json::serialize(inventory) << '\n';
}
