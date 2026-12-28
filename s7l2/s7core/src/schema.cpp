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

class SchemaInputProxy final : public Element
{
public:
    SchemaInputProxy(SignalType type, std::shared_ptr<void> state)
        : Element("SchemaInputProxy")
        , state_(std::move(state))
    {
        register_output(0, port_names::out, type, state_.get());
    }

    void step() override {}

private:
    std::shared_ptr<void> state_;
};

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

std::optional<Schema::ExposedValue> Schema::standalone_value(SignalType type)
{
    switch (type) {
        case SignalType::F64: return RealValue{};
        case SignalType::C64: return ComplexValue{};
        case SignalType::F128: return float128_t{};
        case SignalType::C128: return std::complex<float128_t>{};
        default: return std::nullopt;
    }
}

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
            if (!sources[i]) sources[i] = exposed_inputs_[i].fixed_storage();
        }
    }
    Element::bind_inputs(sources);
    bound_input_count_ = bindings.size();
    ensure_compiled_runtime();
}

void Schema::step() {
    ensure_compiled_runtime();

    for (std::size_t index = 0; index < exposed_inputs_.size(); ++index) {
        // Borrow the state; a shared_ptr copy would add two atomic updates per input.
        auto& state = *static_cast<ExposedValue*>(exposed_input_states_[index].get());
        std::visit([&](auto& value) { value = read_input<std::remove_cvref_t<decltype(value)>>(index); }, state);
    }

    compiled_runtime_->step();

    for (std::size_t index = 0; index < exposed_output_sources_.size(); ++index) {
        auto& value = exposed_output_values_[index];
        const auto source = exposed_output_sources_[index];
        std::visit([source](auto& scalar) { scalar = *static_cast<const std::remove_reference_t<decltype(scalar)>*>(source); },
                   value);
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
    if (port.fixed_value) {
        const bool valid = std::visit([&](auto value) {
            const auto type = std::is_same_v<decltype(value), double> ? SignalType::F64 : SignalType::F128;
            return type == port.type && !math::isnan(value) && !math::isinf(value) &&
                   (!port.positive_fixed_value || value > 0);
        }, *port.fixed_value);
        if (port.array || !valid) throw std::invalid_argument("Invalid fixed value on exposed input '" + port.name + "'.");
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
    if (auto storage = standalone_value(type); !array && storage) {
        exposed_output_values_.push_back(*storage);
        value = std::visit([](auto& scalar) -> void* { return &scalar; }, exposed_output_values_.back());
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
    const auto check_type = [this](const ExposedPort& port) {
        if (!standalone_value(port.type)) {
            throw std::invalid_argument("Schema '" + name_ + "' requires a parent graph to bind port '" +
                                        port.name + "' of type " + std::string(signal_type_name(port.type)) + ".");
        }
    };
    for (const auto& input : exposed_inputs_) check_type(input);
    for (const auto& output : exposed_outputs_) check_type(output);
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
        auto state = std::make_shared<ExposedValue>(*standalone_value(input.type));
        auto binding = std::visit([&](auto& scalar) { return std::shared_ptr<void>(state, &scalar); }, *state);
        const std::string proxyId = "__schema_input_" + std::to_string(index);
        executable.add_element(proxyId, [type = input.type, binding = std::move(binding)] {
            return std::make_unique<SchemaInputProxy>(type, binding);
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

