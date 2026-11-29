// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#pragma once

#include <s7/core.hpp>
#include <s7/observe.hpp>
#include <s7/element_registry.hpp>
#include <s7/element_catalog.hpp>
#include <s7/net.hpp>
#include <s7/schema_library.hpp>

#include <boost/json.hpp>

#include <algorithm>
#include <span>
#include <cstring>
#include <array>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace s7studio::runtime {

// A schema from its JSON, built by the one S7 builder (SchemaLibraryLoader,
// ADR-030) with the built-in and network elements registered.
inline s7::Schema buildSchema(const boost::json::value& schemaJson)
{
    auto& registry = s7::ElementRegistry::instance();
    s7::register_builtin_elements(registry);
    s7::register_net_elements(registry);
    if (schemaJson.is_object() && !schemaJson.as_object().contains("name")) {
        auto named = schemaJson.as_object();
        named["name"] = "s7studio_demo";
        return s7::SchemaLibraryLoader::build_schema(named, registry);
    }
    return s7::SchemaLibraryLoader::build_schema(schemaJson, registry);
}

// The final value of each listed element's first output.
inline std::vector<std::string> collectSamples(const std::vector<std::string>& elementIds, const s7::NodeRuntime& runtime)
{
    s7::ObservationService observation(runtime);
    std::vector<std::string> lines;
    lines.reserve(elementIds.size());

    for (const auto& id : elementIds) {
        const struct { const std::string& id; } element{id};
        // Sinks (recordings, network and device outputs) have no output to
        // sample: asking for port 0 throws, which used to fail every finished
        // run of a diagram with a RecordingSink.
        const s7::ArrayDescriptor* array = nullptr;
        try {
            array = runtime.array_output_descriptor(element.id, 0);
        } catch (const std::out_of_range&) {
            continue;
        }
        if (array) continue;
        const auto sample = observation.sample_output(element.id, 0);
        std::ostringstream out;
        out << element.id << '[' << sample.port << "]=";
        if (sample.is_complex()) {
            out << '<' << s7::signal_type_name(sample.type) << '>';
        } else {
            out << sample.to_display_double();
        }
        lines.push_back(out.str());
    }

    return lines;
}

inline std::vector<std::string> collectSamples(const s7::Schema& schema, const s7::NodeRuntime& runtime)
{
    std::vector<std::string> ids;
    for (const auto& element : schema.elements()) ids.push_back(element.id);
    return collectSamples(ids, runtime);
}

inline void validateSchema(const s7::Schema& schema)
{
    const auto validation = s7::Validator::validate(schema);
    if (!validation.ok()) {
        std::ostringstream out;
        for (const auto& error : validation.errors) {
            out << error << '\n';
        }
        throw std::runtime_error(out.str());
    }
}

// Get available element types for UI
inline std::vector<std::string> getAvailableElementTypes()
{
    auto& registry = s7::ElementRegistry::instance();
    return registry.element_types();
}

// Get element catalog for UI
inline s7::ElementCatalogService getElementCatalog()
{
    auto& registry = s7::ElementRegistry::instance();
    return s7::ElementCatalogService(registry);
}

} // namespace s7studio::runtime

