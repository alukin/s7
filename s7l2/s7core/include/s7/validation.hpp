// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_VALIDATION_HPP
#define S7CORE_INCLUDE_S7_VALIDATION_HPP

#include "s7/schema.hpp"
#include "s7/coupled_integration.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace s7 {

struct ValidationResult {
    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    [[nodiscard]] bool ok() const;
};

class Validator {
public:
    static ValidationResult validate(const Schema& schema);
};

namespace detail {

// One exposed port of a flattened nested schema (ADR-024): a wire of the
// declared type between the parent's connection and the internal port.
// Validation, type and rate inference and the cycle check treat it like any
// direct-feedthrough element; the compiler never steps it, binding its
// consumers to its source instead. A nested schema with a rate of its own
// pins it at its ports, as the schema element itself declared it. An unwired
// port with a fixed value owns that value and has no incoming edge.
class SchemaPort final : public Element {
public:
    SchemaPort(std::string owner, const Schema::ExposedPort& port, bool input, std::size_t index,
               std::optional<Rate> rate = std::nullopt)
        : Element("SchemaPort"), owner_(std::move(owner)), name_(port.name), input_(input), index_(index),
          rate_(rate), array_(port.array), fixed_(port.fixed_value)
    {
        const auto* descriptor = array_ ? &*array_ : nullptr;
        if (!fixed_) register_input(0, port_names::in, port.type, nullptr, descriptor);
        auto* value = fixed_ ? std::visit([](auto& scalar) -> void* { return &scalar; }, *fixed_) : nullptr;
        register_output(0, port_names::out, port.type, value, descriptor);
    }

    [[nodiscard]] std::optional<Rate> declared_rate() const override { return rate_; }

    void step() override { throw std::logic_error("SchemaPort '" + owner_ + "' is bound through, never stepped."); }

    // Path id of the nested schema, the exposed port's name and index, and
    // whether it is an exposed input (otherwise an exposed output).
    [[nodiscard]] const std::string& owner() const { return owner_; }
    [[nodiscard]] const std::string& name() const { return name_; }
    [[nodiscard]] bool input() const { return input_; }
    [[nodiscard]] std::size_t index() const { return index_; }
    [[nodiscard]] bool is_fixed() const { return fixed_.has_value(); }

private:
    std::string owner_;
    std::string name_;
    bool input_;
    std::size_t index_;
    std::optional<Rate> rate_;
    const std::optional<ArrayDescriptor> array_;
    decltype(Schema::ExposedPort::fixed_value) fixed_;
};

// The schema compiled and checked in place of a schema with nested schemas:
// every nested schema is replaced by its elements (ids "nested/inner") and a
// SchemaPort per exposed port (ids "nested:in:name", "nested:out:name"), so
// it behaves exactly like its inlined contents. A nested schema's own rate,
// when it differs from the rate seeding the schema containing it, pins its
// ports and seeds its elements, as it did for the schema element. A Schema is
// never copied: specs are.
struct FlatSchema {
    std::unique_ptr<Schema> schema;
    std::vector<std::string> errors;
    // Path id of every flattened nested schema -> the SchemaPort id of each of
    // its exposed outputs, by output index.
    std::unordered_map<std::string, std::vector<std::string>> nested_outputs;
    // The rate seeding each element inside a nested schema with a rate of its
    // own; other elements are seeded by the top-level schema's rate.
    std::unordered_map<std::string, Rate> seeds;
};
[[nodiscard]] FlatSchema flatten_schema(const Schema& schema, bool experimental_arrays);

// Validation that keeps what it created: every element is created exactly
// once (null where creation failed). The compiler builds the graph from these
// instances and the flattened schema.
struct CheckedSchema {
    struct CoupledRegion {
        CoupledMethod method{CoupledMethod::None};
        Rate rate;
        float128_t step_seconds{};
        SignalType state_type{SignalType::F64};
        int substeps{1};
        std::vector<std::string> states;
        std::vector<Connection> derivative_connections;
        std::vector<std::string> upstream_states;
        std::vector<std::string> rhs;
    };
    std::vector<std::string> errors;
    // The flattened schema everything below refers to (elements[i] belongs to
    // flat->elements()[i]); null only if flattening failed.
    std::unique_ptr<Schema> flat;
    std::unordered_map<std::string, std::vector<std::string>> nested_outputs;
    std::vector<std::unique_ptr<Element>> elements;
    std::vector<std::string> trapezoid_rhs;
    // Resolved rate of each element, when validation succeeded.
    std::unordered_map<std::string, Rate> rates;
    // Rate domains (ADR-022): one per distinct rate, in step order (every
    // Resampler's input domain before its output domain). A rate round trip
    // divides a rate into several domains by round-trip depth (ADR-033).
    std::vector<Rate> domain_rates;
    // Resamplers that change the rate: element id, input domain, output domain
    // (indices into domain_rates).
    struct DomainLink {
        std::string resampler;
        std::size_t input{};
        std::size_t output{};
    };
    std::vector<DomainLink> domain_links;
    std::vector<CoupledRegion> coupled_regions;
    // The rate domain of every element (index into domain_rates).
    std::unordered_map<std::string, std::size_t> domain_of;
};
[[nodiscard]] CheckedSchema check_schema(const Schema& schema);
[[nodiscard]] CheckedSchema check_local_schema(const Schema& schema);
[[nodiscard]] CheckedSchema check_local_schema(const Schema& schema, std::vector<TimingAdjustment>* adjustments);
[[nodiscard]] CheckedSchema check_experimental_array_schema(const Schema& schema);
// check_schema_structure that also admits registered array elements, as
// check_local_schema does (distributed planning of array-valued graphs).
[[nodiscard]] CheckedSchema check_local_schema_structure(const Schema& schema);
// Placement/causality preflight when a diagram has not supplied a model rate.
// Checks factories, types, wiring and memory cycles; never invents a rate or
// prepares numerical stages. Compilation still uses strict check_schema().
[[nodiscard]] CheckedSchema check_schema_structure(const Schema& schema);

} // namespace detail

} // namespace s7

#endif // S7CORE_INCLUDE_S7_VALIDATION_HPP
