// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_GRAPH_HPP
#define S7CORE_INCLUDE_S7_GRAPH_HPP

#include "s7/element.hpp"
#include "s7/rate.hpp"
#include "s7/coupled_integration.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace s7 {

class RateChangingElement;

// The elements of one rate domain (ADR-022), in the same orders as the whole
// graph's execution records, plus the Resamplers whose input it feeds.
struct RateDomain {
    Rate rate;
    std::vector<Element*> causal_execution;
    std::vector<Element*> memory_execution;
    std::vector<Element*> trapezoid_rhs_execution;
    std::vector<RateChangingElement*> captures;
};


struct ExecutableGraph {
    struct CoupledRegion {
        CoupledMethod method{CoupledMethod::None};
        Rate rate;
        float128_t step_seconds{};
        SignalType state_type{SignalType::F64};
        int substeps{1};
        std::vector<std::string> state_ids;
        std::vector<std::string> upstream_state_ids;
        std::vector<void*> states;
        std::vector<const void*> derivatives;
        std::vector<Element*> rhs_execution;
    };
    std::string schema_name;
    std::string runtime_instance_uuid;
    std::string schema_instance_uuid;
    std::unordered_map<std::string, std::unique_ptr<Element>> elements;
    std::unordered_map<std::string, std::string> instance_uuid_to_id;
    std::unordered_map<std::string, std::string> id_to_instance_uuid;
    std::vector<std::string> causal_order;
    std::vector<std::string> memory_order;
    // Stateless derivative dependencies replayed only during an implicit solve.
    std::vector<std::string> trapezoid_rhs;
    // Compiled dispatch records parallel to the ID orders above. The map owns
    // each heap-allocated Element; moving this graph does not move its elements.
    std::vector<Element*> causal_execution;
    std::vector<Element*> memory_execution;
    std::vector<Element*> trapezoid_rhs_execution;
    // Rate inference result: the rate of every element, declared, seeded or
    // inferred (doc/S7_Sample_Rate_Model.md). Model time must agree with it.
    std::unordered_map<std::string, Rate> rates;
    // One domain per distinct rate, in step order: a Resampler's input domain
    // comes before its output domain. A single-rate graph has one. A rate
    // round trip divides a rate into several domains (ADR-033); the runtime
    // then interleaves their samples in time order.
    std::vector<RateDomain> domains;
    // Rate-changing links between domains (indices into domains).
    std::vector<std::pair<std::size_t, std::size_t>> domain_links;
    std::vector<CoupledRegion> coupled_regions;
    // Each flattened nested schema (ADR-024), by path id: the element output
    // behind each of its exposed outputs, so its outputs stay addressable
    // although the schema itself is not an element of this graph.
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::size_t>>> output_aliases;
    // The domain (index into domains) of every element, set by Compiler.
    std::unordered_map<std::string, std::size_t> domain_of;

private:
    friend class Compiler;
    friend class NodeRuntime;
    bool array_ports_validated_{};
};

} // namespace s7

#endif // S7CORE_INCLUDE_S7_GRAPH_HPP
