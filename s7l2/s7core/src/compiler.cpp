// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/core.hpp"
#include "s7/array_port.hpp"
#include "s7/type_inference.hpp"

#include <queue>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <unordered_map>

#include <boost/uuid/name_generator_sha1.hpp>
#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid.hpp>
#include <boost/uuid/uuid_io.hpp>

#include "causal_prototype.hpp"

namespace s7 {
namespace {

using detail::PrototypeInfo;
using detail::PrototypeMap;

std::string join_errors(const std::vector<std::string>& errors) {
    std::ostringstream builder;
    for (std::size_t i = 0; i < errors.size(); ++i) {
        builder << " - " << errors[i];
        if (i + 1 < errors.size()) {
            builder << '\n';
        }
    }
    return builder.str();
}

std::string validated_or_generated_uuid(const std::string& candidate) {
    if (candidate.empty()) {
        return boost::uuids::to_string(boost::uuids::random_generator()());
    }

    try {
        const boost::uuids::string_generator generator;
        return boost::uuids::to_string(generator(candidate));
    } catch (const std::exception&) {
        throw std::invalid_argument("Invalid UUID string provided to compiler identity metadata.");
    }
}

std::string element_instance_uuid_for(const std::string& schema_instance_uuid,
                                      const std::string& element_id) {
    const boost::uuids::string_generator generator;
    const auto schema_uuid = generator(schema_instance_uuid);
    const boost::uuids::name_generator_sha1 name_generator(schema_uuid);
    return boost::uuids::to_string(name_generator(element_id));
}

class CausalScheduler {
public:
    static std::vector<std::string> schedule(const Schema& schema,
                                             const PrototypeMap& prototypes,
                                             const std::vector<std::string>& causal_nodes) {
        std::unordered_map<std::string, int> indegree;
        std::unordered_map<std::string, std::vector<std::string>> adjacency;

        for (const auto& id : causal_nodes) {
            indegree[id] = 0;
            adjacency[id] = {};
        }

        for (const auto& connection : schema.connections()) {
            const auto& from_info = prototypes.at(connection.from_element);
            const auto& to_info = prototypes.at(connection.to_element);

            if (feedthrough_edge(from_info, to_info)) {
                adjacency[connection.from_element].push_back(connection.to_element);
                indegree[connection.to_element] += 1;
            }
        }

        std::queue<std::string> ready;
        for (const auto& id : causal_nodes) {
            if (indegree[id] == 0) {
                ready.push(id);
            }
        }

        std::vector<std::string> order;
        order.reserve(indegree.size());

        while (!ready.empty()) {
            auto id = ready.front();
            ready.pop();
            order.push_back(id);

            for (const auto& next : adjacency[id]) {
                indegree[next] -= 1;
                if (indegree[next] == 0) {
                    ready.push(next);
                }
            }
        }

        if (order.size() != causal_nodes.size()) {
            throw std::runtime_error("Compiler failed to produce a causal schedule for stateless elements.");
        }

        return order;
    }
};

} // namespace

ExecutableGraph Compiler::compile(const Schema& schema) {
    return compile(schema, {}, {});
}

ExecutableGraph Compiler::compile(const Schema& nested_schema,
                                  std::string runtime_instance_uuid,
                                  std::string schema_instance_uuid) {
    return compile_impl(nested_schema, std::move(runtime_instance_uuid), std::move(schema_instance_uuid), false);
}

ExecutableGraph Compiler::compile_experimental_arrays(const Schema& schema) {
    return compile_impl(schema, {}, {}, true);
}

ExecutableGraph Compiler::compile_with_timing_adjustments(const Schema& schema,
                                                           std::vector<TimingAdjustment>& adjustments) {
    std::vector<TimingAdjustment> resolved;
    auto graph = compile_impl(schema, {}, {}, false, &resolved);
    adjustments = std::move(resolved);
    return graph;
}

ExecutableGraph Compiler::compile_impl(const Schema& nested_schema,
                                       std::string runtime_instance_uuid,
                                       std::string schema_instance_uuid,
                                       bool experimental_arrays,
                                       std::vector<TimingAdjustment>* adjustments) {
    // Validation creates every element once; the graph is built from them.
    auto checked = experimental_arrays ? detail::check_experimental_array_schema(nested_schema)
                                       : detail::check_local_schema(nested_schema, adjustments);
    if (!checked.errors.empty()) {
        throw std::invalid_argument("Schema validation failed:\n" + join_errors(checked.errors));
    }
    // Everything below works on the flattened schema (ADR-024).
    const Schema& schema = *checked.flat;

    ExecutableGraph executable_graph;
    executable_graph.array_ports_validated_ = true;
    executable_graph.schema_name = schema.name();
    executable_graph.runtime_instance_uuid = validated_or_generated_uuid(runtime_instance_uuid);
    executable_graph.schema_instance_uuid = validated_or_generated_uuid(schema_instance_uuid);

    // The exposed ports of flattened nested schemas are wires: they are
    // scheduled like other elements, but never stepped or kept, and every
    // consumer binds to the element output that drives them.
    std::unordered_set<std::string> schema_ports;
    std::unordered_set<std::string> fixed_ports;
    std::unordered_map<std::string, std::pair<std::string, std::size_t>> driver; // "to:port" -> source
    for (const auto& connection : schema.connections()) {
        driver.emplace(connection.to_element + ":" + std::to_string(connection.to_port),
                       std::pair{connection.from_element, connection.from_port});
    }
    PrototypeMap prototypes;
    for (std::size_t index = 0; index < schema.elements().size(); ++index) {
        const auto& spec = schema.elements()[index];
        if (const auto* port = dynamic_cast<const detail::SchemaPort*>(checked.elements[index].get())) {
            if (!port->is_fixed()) {
                prototypes.emplace(spec.id, PrototypeInfo{*port});
                schema_ports.insert(spec.id);
                checked.elements[index].reset();
                continue;
            }
            fixed_ports.insert(spec.id);
        }
        auto element = std::move(checked.elements[index]);
        const auto element_instance_uuid = element_instance_uuid_for(executable_graph.schema_instance_uuid, spec.id);
        if (executable_graph.instance_uuid_to_id.contains(element_instance_uuid)) {
            throw std::invalid_argument("Duplicate generated element instance UUID for element id: '" + spec.id + "'.");
        }
        prototypes.emplace(spec.id,
                           PrototypeInfo{*element});
        executable_graph.instance_uuid_to_id.emplace(element_instance_uuid, spec.id);
        executable_graph.id_to_instance_uuid.emplace(spec.id, element_instance_uuid);
        executable_graph.elements.emplace(spec.id, std::move(element));
    }

    for (const auto& spec : schema.elements()) {
        const auto& info = prototypes.at(spec.id);
        if (info.has_causal_memory) {
            executable_graph.memory_order.push_back(spec.id);
        } else {
            executable_graph.causal_order.push_back(spec.id);
        }
    }
    // The element output behind a chain of SchemaPorts (validation rejected
    // unconnected ports and direct-feedthrough cycles, so the chain ends).
    const auto source_of = [&](std::pair<std::string, std::size_t> source) {
        while (schema_ports.contains(source.first)) source = driver.at(source.first + ":0");
        return source;
    };

    std::unordered_set<std::string> driven_inputs;
    driven_inputs.reserve(schema.connections().size());

    std::unordered_map<std::string, std::vector<InputBinding>> element_inputs;
    for (const auto& spec : schema.elements()) {
        if (schema_ports.contains(spec.id)) continue;
        const auto& info = prototypes.at(spec.id);
        element_inputs.emplace(spec.id, std::vector<InputBinding>(info.input_count));
    }

    for (const auto& connection : schema.connections()) {
        const auto key = connection.to_element + ":" + std::to_string(connection.to_port);
        if (!driven_inputs.insert(key).second) {
            throw std::runtime_error("Input port " + std::to_string(connection.to_port) + " of '" +
                                     connection.to_element + "' has multiple drivers.");
        }
        if (schema_ports.contains(connection.to_element)) continue;

        const auto [from_element, from_port] = source_of({connection.from_element, connection.from_port});
        const auto& producer = *executable_graph.elements.at(from_element);
        const auto source = producer.output_ports();
        if (from_port >= source.size()) {
            throw std::runtime_error("Connection from '" + from_element + "' uses invalid output port " +
                                     std::to_string(from_port) + ".");
        }

        if (source[from_port].array_descriptor) {
            const auto& slot = dynamic_cast<const ArrayElement&>(producer).array_output(from_port);
            auto& consumer = dynamic_cast<ArrayElement&>(*executable_graph.elements.at(connection.to_element));
            consumer.bind_array_input(connection.to_port, slot);
        } else {
            element_inputs[connection.to_element][connection.to_port] = source[from_port].value_ptr;
        }
    }

    // Validation gave every element its resolved rate (adopt_rate) before
    // binding; nested schemas are already flattened (ADR-024).

    for (auto& [id, bindings] : element_inputs) {
        auto& element = *executable_graph.elements.at(id);
        for (std::size_t port = 0; port < bindings.size(); ++port) {
            if (bindings[port] == nullptr && !element.input_ports()[port].array_descriptor) {
                throw std::runtime_error("Compiler produced an unresolved input binding for element '" + id +
                                         "' at input port " + std::to_string(port) + ".");
            }
        }

        element.bind_inputs(bindings);
    }

    executable_graph.causal_order =
        CausalScheduler::schedule(schema, prototypes, executable_graph.causal_order);
    // Dropping the ports keeps a valid order: each port's consumers already
    // come after its source.
    std::erase_if(executable_graph.causal_order, [&](const std::string& id) {
        return schema_ports.contains(id) || fixed_ports.contains(id);
    });
    if (const auto& requested = nested_schema.causal_order()) {
        if (requested->size() != executable_graph.causal_order.size()) {
            throw std::invalid_argument("causal_order must contain every flattened direct-feedthrough element exactly once.");
        }
        std::unordered_map<std::string, std::size_t> rank;
        for (std::size_t i = 0; i < requested->size(); ++i) {
            const auto& id = (*requested)[i];
            const auto found = executable_graph.elements.find(id);
            if (found == executable_graph.elements.end() || fixed_ports.contains(id) ||
                found->second->has_causal_memory() || !rank.emplace(id, i).second) {
                throw std::invalid_argument("causal_order contains an unknown, memory or duplicate element: '" + id + "'.");
            }
        }
        for (const auto& connection : schema.connections()) {
            if (schema_ports.contains(connection.to_element) || prototypes.at(connection.to_element).has_causal_memory) continue;
            const auto from = source_of({connection.from_element, connection.from_port}).first;
            if (!fixed_ports.contains(from) && !prototypes.at(from).has_causal_memory &&
                rank.at(from) >= rank.at(connection.to_element)) {
                throw std::invalid_argument("causal_order violates dependency '" + from + "' -> '" + connection.to_element + "'.");
            }
        }
        executable_graph.causal_order = *requested;
    }
    const std::unordered_set<std::string> trapezoid_rhs(checked.trapezoid_rhs.begin(), checked.trapezoid_rhs.end());
    for (const auto& id : executable_graph.causal_order) {
        if (trapezoid_rhs.contains(id)) executable_graph.trapezoid_rhs.push_back(id);
    }
    const auto resolve = [&elements = executable_graph.elements](const std::vector<std::string>& order,
                                                                  std::vector<Element*>& execution) {
        execution.reserve(order.size());
        for (const auto& id : order) execution.push_back(elements.at(id).get());
    };
    resolve(executable_graph.causal_order, executable_graph.causal_execution);
    resolve(executable_graph.memory_order, executable_graph.memory_execution);
    resolve(executable_graph.trapezoid_rhs, executable_graph.trapezoid_rhs_execution);
    // Split the execution records by rate domain, keeping their order.
    for (std::size_t index = 0; index < checked.domain_rates.size(); ++index) {
        RateDomain domain;
        domain.rate = checked.domain_rates[index];
        const auto split = [&](const std::vector<std::string>& ids, std::vector<Element*>& records) {
            for (const auto& id : ids) {
                if (checked.domain_of.at(id) == index) records.push_back(executable_graph.elements.at(id).get());
            }
        };
        split(executable_graph.causal_order, domain.causal_execution);
        split(executable_graph.memory_order, domain.memory_execution);
        split(executable_graph.trapezoid_rhs, domain.trapezoid_rhs_execution);
        executable_graph.domains.push_back(std::move(domain));
    }
    for (const auto& link : checked.domain_links) {
        executable_graph.domains[link.input].captures.push_back(
            dynamic_cast<RateChangingElement*>(executable_graph.elements.at(link.resampler).get()));
        executable_graph.domain_links.emplace_back(link.input, link.output);
    }
    executable_graph.domain_of = checked.domain_of;
    for (const auto& id : schema_ports) {
        checked.rates.erase(id);
        executable_graph.domain_of.erase(id);
    }
    executable_graph.rates = std::move(checked.rates);
    for (const auto& checked_region : checked.coupled_regions) {
        ExecutableGraph::CoupledRegion region;
        region.method = checked_region.method;
        region.rate = checked_region.rate;
        region.step_seconds = checked_region.step_seconds;
        region.state_type = checked_region.state_type;
        region.substeps = checked_region.substeps;
        region.state_ids = checked_region.states;
        region.upstream_state_ids = checked_region.upstream_states;
        for (const auto& id : checked_region.states) {
            auto* element = executable_graph.elements.at(id).get();
            region.states.push_back(element->output_ports()[0].value_ptr);
        }
        for (const auto& edge : checked_region.derivative_connections) {
            // A derivative may be fed through a flattened nested schema's port.
            const auto [from_element, from_port] = source_of({edge.from_element, edge.from_port});
            const auto* source = executable_graph.elements.at(from_element).get();
            region.derivatives.push_back(source->output_ports()[from_port].value_ptr);
        }
        const std::unordered_set<std::string> rhs(checked_region.rhs.begin(), checked_region.rhs.end());
        for (const auto& id : executable_graph.causal_order) {
            if (rhs.contains(id)) region.rhs_execution.push_back(executable_graph.elements.at(id).get());
        }
        executable_graph.coupled_regions.push_back(std::move(region));
    }
    // A flattened nested schema keeps its id for addressing its outputs
    // (observers, probes, NodeRuntime::output_of) and its instance UUID.
    for (const auto& [nested, ports] : checked.nested_outputs) {
        auto& outputs = executable_graph.output_aliases[nested];
        for (const auto& port : ports) outputs.push_back(source_of({port, 0}));
        const auto uuid = element_instance_uuid_for(executable_graph.schema_instance_uuid, nested);
        if (!executable_graph.instance_uuid_to_id.emplace(uuid, nested).second) {
            throw std::invalid_argument("Duplicate generated element instance UUID for element id: '" + nested + "'.");
        }
        executable_graph.id_to_instance_uuid.emplace(nested, uuid);
    }
    return executable_graph;
}

} // namespace s7

