// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/core.hpp"

#include <boost/uuid/random_generator.hpp>
#include <boost/uuid/uuid_io.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

namespace s7 {

namespace {

struct ExposedInputState {
    explicit ExposedInputState(const SignalType t)
        : type(t)
    {
    }

    SignalType type{SignalType::F64};
    RealValue scalar{};
    ComplexValue complex{};
};

class SchemaInputProxy final : public Element
{
public:
    SchemaInputProxy(const SignalType type, std::shared_ptr<ExposedInputState> state)
        : Element("SchemaInputProxy")
        , type_(type)
        , state_(std::move(state))
    {
        if (!state_) {
            throw std::invalid_argument("SchemaInputProxy requires a non-null state handle.");
        }
        register_output(0,
                        port_names::out,
                        type_,
                        type_ == SignalType::C64
                            ? static_cast<void*>(&state_->complex)
                            : static_cast<void*>(&state_->scalar));
    }

    void step() override {}

private:
    SignalType type_;
    std::shared_ptr<ExposedInputState> state_;
};

// Exposed ports of a nested schema are backed by F64 or C64 storage
// (ExposedInputState, ExposedOutputValue), so no other type may cross the
// boundary of a schema used as an element. A top-level schema's exposed ports
// are only boundary metadata and accept any type.
void require_exposable_type(const char* direction, const std::string& name, const SignalType type)
{
    if (type != SignalType::F64 && type != SignalType::C64) {
        throw std::invalid_argument(std::string("Schema exposed ") + direction + " '" + name + "' has type " +
                                    std::string(signal_type_name(type)) +
                                    "; nested schemas expose only F64 and C64 ports.");
    }
}

auto random_uuid_string() -> std::string
{
    return boost::uuids::to_string(boost::uuids::random_generator()());
}

} // namespace

Schema::Schema(std::string name)
    : Element("Schema", true)
    , name_(std::move(name))
{
}

Schema::~Schema() = default;
Schema::Schema(Schema&&) = default;
Schema& Schema::operator=(Schema&&) noexcept = default;

void Schema::set_causal_order(std::vector<std::string> order)
{
    causal_order_ = std::move(order);
    invalidate_compiled_runtime();
}

void Schema::bind_inputs(std::span<const InputBinding> bindings)
{
    require_standalone_scalar_ports();
    std::vector<InputBinding> sources(bindings.begin(), bindings.end());
    if (sources.size() == exposed_inputs_.size()) {
        for (std::size_t i = 0; i < sources.size(); ++i) {
            const auto& fixed = exposed_inputs_[i].fixed_value;
            if (!sources[i] && fixed) sources[i] = &*fixed;
        }
    }
    Element::bind_inputs(sources);
    bound_input_count_ = bindings.size();
    ensure_compiled_runtime();
}

void Schema::step() {
    ensure_compiled_runtime();

    for (std::size_t index = 0; index < exposed_inputs_.size(); ++index) {
        const auto& input = exposed_inputs_[index];
        // Borrow the state; a shared_ptr copy would add two atomic updates per input.
        auto* const state = static_cast<ExposedInputState*>(exposed_input_states_[index].get());
        if (input.type == SignalType::C64) {
            state->complex = read_input<ComplexValue>(index);
        } else {
            state->scalar = read_input<RealValue>(index);
        }
    }

    compiled_runtime_->step();

    for (std::size_t index = 0; index < exposed_output_sources_.size(); ++index) {
        auto& value = exposed_output_values_[index];
        const auto source = exposed_output_sources_[index];
        if (value.type == SignalType::C64) {
            value.complex = bound_value<SignalType::C64>(source);
        } else {
            value.scalar = bound_value<SignalType::F64>(source);
        }
    }
}

void Schema::add_element(std::string id, ElementFactory factory) {
    add_element(ElementSpec{std::move(id), std::move(factory), {}});
}

void Schema::add_element(std::string id, GenericElement element) {
    add_element(ElementSpec{std::move(id), {}, std::move(element)});
}

void Schema::add_element(ElementSpec spec) {
    elements_.push_back(std::move(spec));
    invalidate_compiled_runtime();
}

void Schema::connect(std::string from_element,
                     std::size_t from_port,
                     std::string to_element,
                     std::size_t to_port) {
    connections_.push_back(Connection{std::move(from_element), from_port, std::move(to_element), to_port});
    invalidate_compiled_runtime();
}

void Schema::expose_input(std::string name,
                          const SignalType type,
                          std::string to_element,
                          const std::size_t to_port)
{
    expose_input({std::move(name), type, std::move(to_element), to_port});
}

void Schema::expose_input(ExposedPort port)
{
    if (port.name.empty()) {
        throw std::invalid_argument("Schema exposed input name must not be empty.");
    }

    for (const auto& existing : exposed_inputs_) {
        if (existing.name == port.name) {
            throw std::invalid_argument("Schema exposed input name is duplicated: '" + port.name + "'.");
        }
    }
    if (port.array && (port.array->rank() == 0 || port.array->type() != port.type)) {
        throw std::invalid_argument("Invalid array descriptor on exposed input '" + port.name + "'.");
    }
    if (port.fixed_value && (port.type != SignalType::F64 || port.array || !std::isfinite(*port.fixed_value) ||
        (port.positive_fixed_value && *port.fixed_value <= 0))) {
        throw std::invalid_argument("Invalid fixed value on exposed input '" + port.name + "'.");
    }

    const std::size_t portIndex = exposed_inputs_.size();
    exposed_inputs_.push_back(std::move(port));
    register_input(portIndex, exposed_inputs_.back().name, exposed_inputs_.back().type, nullptr);
    invalidate_compiled_runtime();
}

void Schema::expose_output(std::string name,
                           const SignalType type,
                           std::string from_element,
                           const std::size_t from_port)
{
    expose_output({std::move(name), type, std::move(from_element), from_port});
}

void Schema::expose_output(ExposedPort port)
{
    if (port.name.empty()) {
        throw std::invalid_argument("Schema exposed output name must not be empty.");
    }
    if (port.fixed_value) {
        throw std::invalid_argument("An exposed output cannot have a fixed input value.");
    }

    for (const auto& existing : exposed_outputs_) {
        if (existing.name == port.name) {
            throw std::invalid_argument("Schema exposed output name is duplicated: '" + port.name + "'.");
        }
    }
    const auto type = port.type;
    const bool array = port.array.has_value();
    if (array && (port.array->rank() == 0 || port.array->type() != type)) {
        throw std::invalid_argument("Invalid array descriptor on exposed output '" + port.name + "'.");
    }

    exposed_outputs_.push_back(std::move(port));
    void* value = nullptr;
    if (!array) {
        exposed_output_values_.push_back(ExposedOutputValue{type, RealValue{}, ComplexValue{}});
        auto& storage = exposed_output_values_.back();
        value = type == SignalType::C64 ? static_cast<void*>(&storage.complex) : static_cast<void*>(&storage.scalar);
    }
    register_output(exposed_outputs_.size() - 1, exposed_outputs_.back().name, type, value);
    invalidate_compiled_runtime();
}

bool Schema::has_array_ports() const
{
    const auto shaped = [](const ExposedPort& port) { return port.array.has_value(); };
    return std::ranges::any_of(exposed_inputs_, shaped) || std::ranges::any_of(exposed_outputs_, shaped);
}

const std::string& Schema::name() const {
    return name_;
}

const std::vector<ElementSpec>& Schema::elements() const {
    return elements_;
}

const std::vector<Connection>& Schema::connections() const {
    return connections_;
}

void Schema::adopt_rate(const Rate& rate) {
    if (rate_ || parent_rate_ == rate) return;
    parent_rate_ = rate;
    invalidate_compiled_runtime();
}

void Schema::set_rate(const Rate rate) {
    // Rates compare field-wise, so keep the reduced form (and reject zero).
    rate_ = Rate::reduced(rate.numerator, rate.denominator);
    invalidate_compiled_runtime();
}

std::optional<Rate> Schema::rate() const {
    return rate_;
}

void Schema::invalidate_compiled_runtime()
{
    exposed_output_sources_.clear();
    compiled_runtime_.reset();
    exposed_input_states_.clear();
}

void Schema::require_standalone_scalar_ports() const
{
    if (has_array_ports()) {
        throw std::logic_error("Schema '" + name_ + "' requires a parent graph to bind its array ports.");
    }
}

void Schema::ensure_compiled_runtime()
{
    if (compiled_runtime_) {
        return;
    }
    require_standalone_scalar_ports();
    // Runs before a nested schema's first step: from bind_inputs() when a
    // parent graph is compiled, or from step() when used standalone.
    for (const auto& input : exposed_inputs_) require_exposable_type("input", input.name, input.type);
    for (const auto& output : exposed_outputs_) require_exposable_type("output", output.name, output.type);
    // Every exposed-input change invalidates the runtime, so checking here
    // covers inputs exposed after binding and a schema never bound.
    if (bound_input_count_ != exposed_inputs_.size()) {
        throw std::logic_error("Schema '" + name_ + "' has " + std::to_string(exposed_inputs_.size()) +
                               " exposed inputs but " + std::to_string(bound_input_count_) +
                               " input bindings; call bind_inputs() after exposing inputs.");
    }

    const auto effective_rate = rate_ ? rate_ : parent_rate_;
    Schema executable{name_};
    if (effective_rate) executable.set_rate(*effective_rate);
    for (const auto& spec : elements_) {
        executable.add_element(spec);
    }
    for (const auto& connection : connections_) {
        executable.connect(connection.from_element, connection.from_port, connection.to_element, connection.to_port);
    }

    // Built locally and committed with the runtime, so a failed compilation
    // leaves no input state or output binding from a discarded runtime.
    std::vector<std::shared_ptr<void>> inputStates;
    inputStates.reserve(exposed_inputs_.size());
    for (std::size_t index = 0; index < exposed_inputs_.size(); ++index) {
        const auto& input = exposed_inputs_[index];
        auto state = std::make_shared<ExposedInputState>(input.type);
        const std::string proxyId = "__schema_input_" + std::to_string(index);
        executable.add_element(proxyId, [type = input.type, state] {
            return std::make_unique<SchemaInputProxy>(type, state);
        });
        executable.connect(proxyId, 0, input.element, input.port);
        inputStates.push_back(std::move(state));
    }

    if (causal_order_) {
        std::vector<std::string> order;
        for (std::size_t index = 0; index < exposed_inputs_.size(); ++index)
            order.push_back("__schema_input_" + std::to_string(index));
        order.insert(order.end(), causal_order_->begin(), causal_order_->end());
        executable.set_causal_order(std::move(order));
    }
    auto graph = Compiler::compile(executable, random_uuid_string(), random_uuid_string());
    // The nested runtime steps once per parent step, so every internal rate
    // must equal this schema's own rate or, without one, the parent's.
    // With Resamplers inside, other domains may differ; the runtime's
    // model-time check below covers them.
    if (effective_rate && graph.domain_links.empty()) {
        for (const auto& [id, element] : graph.elements) {
            if (const auto declared=element->declared_rate(); declared && *declared!=*effective_rate)
                throw std::invalid_argument("Schema '"+name_+"' "+(rate_ ? "rate" : "parent graph rate "+effective_rate->to_string())
                                            +" conflicts with internal element '"+id+"' at "+declared->to_string()+".");
        }
    }
    auto runtime = std::make_unique<NodeRuntime>(std::move(graph));
    // The nested runtime steps at this schema's rate; its model time lets it
    // schedule any rate domains joined by Resamplers inside it.
    if (effective_rate) runtime->set_model_time_rate(*effective_rate);

    // Resolve each exposed output once. The binding addresses storage of an
    // element owned by runtime, which stays at its heap address until the
    // runtime is destroyed, including across moves of this Schema.
    std::vector<OutputBinding> outputSources;
    outputSources.reserve(exposed_outputs_.size());
    for (const auto& output : exposed_outputs_) {
        const auto internalType = runtime->output_type_of(output.element, output.port);
        if (internalType != output.type) {
            throw std::runtime_error("Exposed output '" + output.name +
                                     "' type does not match internal source port type.");
        }
        outputSources.push_back(runtime->output_binding_of(output.element, output.port));
    }

    exposed_input_states_ = std::move(inputStates);
    exposed_output_sources_ = std::move(outputSources);
    compiled_runtime_ = std::move(runtime);
}

bool ValidationResult::ok() const {
    return errors.empty();
}

} // namespace s7

