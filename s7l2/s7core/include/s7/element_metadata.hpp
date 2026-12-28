// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_ELEMENT_METADATA_HPP
#define S7CORE_INCLUDE_S7_ELEMENT_METADATA_HPP

#include "s7/element.hpp"
#include "s7/array_descriptor.hpp"

#include <string>
#include <vector>
#include <cstdint>
#include <optional>
#include <boost/json.hpp>

namespace s7 {

// Parameter specification
struct ParameterSpec {
    std::string name;                       // Parameter name
    std::string type;                       // "real", "int", "string", "enum", "bool"
    std::string description;                // Human-readable description
    boost::json::value default_value;       // Default value
    std::optional<double> min_value;        // For numeric types
    std::optional<double> max_value;        // For numeric types
    std::vector<std::string> enum_values;   // For enum type
    bool required{false};                          // Must be provided?
    // Set by deployment, not by the diagram's author (e.g. a network boundary's
    // peer nodes, from its pairing): a value in the diagram is overwritten, and
    // Studio shows it read-only.
    bool set_by_deployment{false};
};

// Port specification
struct PortSpec {
    std::string name;                       // Port name
    std::string description;                // Description
    SignalType type = SignalType::F64;      // Used when type_rule is empty
    bool optional{false};                          // Can be omitted?
    // Empty: the port has the fixed `type`. Otherwise a rule over the element's
    // type variables: "T", "component(T)", "component_at_least_f64(T)" or "complex(T)".
    std::string type_rule{};
    std::optional<ArrayDescriptor> array{}; // Omitted for native scalar ports
};

// A type variable of a generic element; port types refer to it by name and
// type inference resolves it (ELEMENT_DEV_GUIDE.md, "Type system").
struct TypeVariableSpec {
    std::string name;                       // "T"
    std::vector<SignalType> allowed;        // types the element supports
    std::string pin_parameter{"type"};      // parameter that pins the type, e.g. "type": "I16"
    // If set and the variable is not pinned, it is the same type as this
    // other variable (an accumulator_type defaults to the input type).
    std::string defaults_to{};
};

// Visual representation hints
struct VisualHints {
    std::string shape;                      // "box", "circle", "triangle", "diamond"
    std::string color;                      // Hex color "#RRGGBB"
    int max_width{0};                          // Suggested width
    int max_height{0};                         // Suggested height
    std::string icon_name;                  // Icon identifier
};

// Variadic input specification
struct VariadicInputSpec {
    bool enabled{false};                           // Element supports variadic inputs?
    std::size_t min_count{0};                  // Minimum inputs
    std::size_t max_count{0};                  // Maximum inputs
    std::string port_name_template;         // "in_{index}" for naming
    SignalType signal_type = SignalType::F64;
    std::string type_rule{};                // as PortSpec::type_rule
    // The array parameter whose length is the input count (e.g. Adder's
    // "weights"); lets tools and type inference know the ports without
    // creating the element.
    std::string count_parameter{};
};

// Complete element metadata
struct ElementMetadata {
    std::string type_name;                  // Unique identifier
    std::string display_name;               // Human-readable name
    std::string description;                // Long description
    std::string category;                   // "basic", "filters", "io", "network", "spectral"
    std::string version;                    // Semantic version
    std::vector<std::string> tags;          // Tags for filtering

    std::vector<PortSpec> input_ports;      // Input specifications
    std::vector<PortSpec> output_ports;     // Output specifications
    std::vector<ParameterSpec> parameters;  // Tunable parameters
    std::vector<TypeVariableSpec> type_variables; // Empty: all port types fixed

    VisualHints visual;                     // For diagram rendering
    VariadicInputSpec variadic_inputs;      // If element supports variadic inputs
    VariadicInputSpec variadic_outputs;     // Same sizing rules for output channels
    std::optional<boost::json::value> schema_definition; // Schema-backed element payload, if any
    std::string library;                    // Owning module or schema library; empty: unavailable
    // Conservative UI/research hint: true only when the element has no mutable
    // history or side effects (Element::has_state() is false). An omitted JSON
    // field remains false, so unknown plugin behavior is never marked stateless.
    bool stateless{false};
};

} // namespace s7

#endif // S7CORE_INCLUDE_S7_ELEMENT_METADATA_HPP

