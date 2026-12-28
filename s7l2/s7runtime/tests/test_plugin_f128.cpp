// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <s7/element_plugin.hpp>
#include <s7/element_registry.hpp>
#include <s7/elements.hpp>

namespace {
const S7PluginInfo info{S7_PLUGIN_API_VERSION, 1, "s7testf128", "1.0.0", "S7 tests"};
}

extern "C" {

const S7PluginInfo* s7_plugin_query() { return &info; }
const char* s7_plugin_manifest_json() { return nullptr; }

void s7_register_elements(void* registry_ptr)
{
    using s7::SignalType;
    auto& registry = *static_cast<s7::ElementRegistry*>(registry_ptr);
    s7::ElementMetadata metadata;
    metadata.type_name = "TestPluginRealParameter";
    metadata.display_name = "Test plugin real parameter";
    metadata.category = "test";
    metadata.output_ports = {{.name = "out", .type_rule = "T"}};
    metadata.parameters = {{.name = "type", .type = "type"},
        {.name = "level", .type = "value", .default_value = 0.5, .min_value = 0.0, .max_value = 1.0}};
    metadata.type_variables = {{.name = "T", .allowed = {SignalType::F64, SignalType::F128}}};
    registry.register_element(s7::ElementDescriptor(metadata.type_name,
        [](const s7::ElementCreationContext& ctx) -> std::unique_ptr<s7::Element> {
            if (ctx.type() == SignalType::F128)
                return std::make_unique<s7::ConstantT<SignalType::F128>>(ctx.get_real_as<s7::float128_t>("level"));
            return std::make_unique<s7::Constant>(ctx.get_real_as<double>("level"));
        }, metadata));
}

}
