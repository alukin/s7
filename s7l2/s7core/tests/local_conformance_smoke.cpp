// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <s7/core.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using s7::SignalType;
using Pair = std::array<double, 2>;

// Independent exact reference from the SF03 handoff. Publication 1 uses
// initialized state; each subsequent publication shows the preceding stage.
constexpr std::array<Pair, 6> states{{
    {1, 0}, {1, -1}, {0, -2}, {-2, -2}, {-4, 0}, {-4, 4}
}};

void require(bool condition, std::string_view message)
{
    if (!condition) throw std::runtime_error(std::string(message));
}

struct Activation {
    char element;
    double input;
    double candidate;
};

using Trace = std::vector<Activation>;

// Delegate the update to the production unit Delay, exposing its real output
// storage and observing the same scalar binding immediately before it steps.
class TracedDelay final : public s7::Element {
public:
    TracedDelay(char element, double initial, Trace& trace)
        : Element("TracedDelay", true, s7::Feedthrough::None),
          element_(element), delay_(initial), trace_(trace)
    {
        register_input(0, "in", SignalType::F64, nullptr);
        register_output(0, "out", SignalType::F64, delay_.output_ports()[0].value_ptr);
    }

    void bind_inputs(std::span<const s7::InputBinding> bindings) override
    {
        Element::bind_inputs(bindings);
        delay_.bind_inputs(bindings);
    }

    void step() override
    {
        const double input = read_input<double>(0);
        delay_.step();
        trace_.push_back({element_, input, delay_.output_ports()[0].as<double>()});
    }

private:
    char element_;
    s7::Delay delay_;
    Trace& trace_;
};

class PeerMemory final : public s7::Element {
public:
    PeerMemory(char element, double initial, Trace& trace)
        : Element("PeerMemory", true, s7::Feedthrough::None),
          element_(element), output_(initial), trace_(trace)
    {
        register_input(0, "peer", SignalType::F64, nullptr);
        register_output(0, "out", SignalType::F64, &output_);
    }

    void step() override
    {
        const double peer = read_input<double>(0);
        output_ += element_ == 'A' ? peer : -peer;
        trace_.push_back({element_, peer, output_});
    }

private:
    char element_;
    double output_;
    Trace& trace_;
};

enum class Fixture { peers, delays };

s7::Schema closed_schema(Fixture fixture, std::string_view order, Trace& trace)
{
    s7::Schema schema("closed_ab");
    schema.set_rate(s7::Rate::from_hz(1000));
    for (const char element : order) {
        const double initial = states[0][element - 'A'];
        schema.add_element(std::string(1, element), [fixture, element, initial, &trace]() -> std::unique_ptr<s7::Element> {
            if (fixture == Fixture::peers) return std::make_unique<PeerMemory>(element, initial, trace);
            return std::make_unique<TracedDelay>(element, initial, trace);
        });
    }
    if (fixture == Fixture::peers) {
        schema.connect("A", 0, "B", 0);
        schema.connect("B", 0, "A", 0);
    } else {
        schema.add_element("next_A", [] { return std::make_unique<s7::Adder>(std::vector<double>{1, 1}); });
        schema.add_element("next_B", [] { return std::make_unique<s7::Adder>(std::vector<double>{1, -1}); });
        schema.connect("A", 0, "next_A", 0);
        schema.connect("B", 0, "next_A", 1);
        schema.connect("B", 0, "next_B", 0);
        schema.connect("A", 0, "next_B", 1);
        schema.connect("next_A", 0, "A", 0);
        schema.connect("next_B", 0, "B", 0);
    }
    return schema;
}

Pair publication(const s7::NodeRuntime& runtime)
{
    return {runtime.real_output_of("A"), runtime.real_output_of("B")};
}

void check_step(s7::NodeRuntime& runtime, Trace& trace, Fixture fixture, std::string_view order,
                std::size_t index)
{
    trace.clear();
    runtime.step();
    const auto name = fixture == Fixture::peers ? "peer memories" : "arithmetic and delays";
    const auto step = std::format("{} {} step {}", name, order, index + 1);
    require(trace.size() == order.size(), step + ": wrong number of memory activations");
    for (std::size_t position = 0; position < order.size(); ++position) {
        const auto& actual = trace[position];
        require(actual.element == order[position], step + ": memory activation order changed");
        const auto memory = actual.element - 'A';
        const double input = fixture == Fixture::peers ? states[index][1 - memory] : states[index + 1][memory];
        std::cout << std::format("{}: {} read {}, staged {}\n", step, actual.element, actual.input, actual.candidate);
        require(actual.input == input,
                std::format("{}: {} read {}, expected {}", step, actual.element, actual.input, input));
        require(actual.candidate == states[index + 1][memory], step + ": wrong staged candidate");
    }
    const auto actual = publication(runtime);
    require(runtime.step_count() == index + 1 && actual == states[index], step + ": wrong boundary publication");
    std::cout << std::format("{}: published ({}, {})\n", step, actual[0], actual[1]);
}

void check_memory_fixture(Fixture fixture, std::string_view order)
{
    Trace trace, second_trace;
    const auto schema = closed_schema(fixture, order, trace);
    auto graph = s7::Compiler::compile(schema);
    require(graph.domains.size() == 1 &&
            graph.memory_order == std::vector<std::string>{std::string(1, order[0]), std::string(1, order[1])},
            "Compiler did not produce the requested one-domain memory order");
    s7::NodeRuntime first(std::move(graph));
    s7::NodeRuntime second(s7::Compiler::compile(closed_schema(fixture, order, second_trace)));
    for (std::size_t index = 0; index + 1 < states.size(); ++index) {
        check_step(first, trace, fixture, order, index);
        if (index == 2) {
            require(second.step_count() == 0 && publication(second) == states[0] && second_trace.empty(),
                    "Stepping the first runtime changed the second runtime");
            check_step(second, second_trace, fixture, order, 0);
            require(first.step_count() == 3 && publication(first) == states[2],
                    "Stepping the second runtime changed the first runtime");
        }
    }
    // Compilation constructs new element instances and staging storage.
    s7::NodeRuntime restarted(s7::Compiler::compile(schema));
    for (std::size_t index = 0; index + 1 < states.size(); ++index) {
        check_step(restarted, trace, fixture, order, index);
    }
}

void check_in_place_control(std::string_view order)
{
    // Deliberately read each value after any preceding in-place write.
    double a = 1;
    double b = 0;
    const auto first_wrong_step = order == "AB" ? 2u : 1u;
    for (std::size_t step = 1; step <= first_wrong_step; ++step) {
        for (const char element : order) {
            if (element == 'A') a += b;
            else b -= a;
        }
        if (step < first_wrong_step) require(Pair{a, b} == states[step], "In-place control diverged early");
    }
    require(Pair{a, b} == Pair{0, -1} && Pair{a, b} != states[first_wrong_step],
            "In-place control escaped the independent next-state comparison");
    std::cout << std::format("in-place {}: staged ({}, {}) diverges at step {}\n", order, a, b, first_wrong_step);
}

class SampleSource final : public s7::Element {
public:
    explicit SampleSource(const double& sample) : Element("SampleSource"), sample_(sample)
    {
        register_output(0, "out", SignalType::F64, &output_);
    }

    void step() override { output_ = sample_; }

private:
    const double& sample_;
    double output_{};
};

class Branch final : public s7::Element {
public:
    Branch(char id, std::string& trace) : Element("Branch"), id_(id), trace_(trace)
    {
        register_input(0, "in", SignalType::F64, nullptr);
        register_output(0, "out", SignalType::F64, &output_);
    }

    void step() override
    {
        const auto input = read_input<double>(0);
        output_ = id_ == 'L' ? 2 * input : input + 3;
        trace_.push_back(id_);
    }

private:
    char id_;
    std::string& trace_;
    double output_{};
};

void check_feedthrough(std::string_view order)
{
    double sample = 0;
    std::string trace;
    s7::Schema schema("direct_branches");
    schema.set_rate(s7::Rate::from_hz(1000));
    schema.add_element("producer", [&] { return std::make_unique<SampleSource>(sample); });
    schema.add_element("L", [&] { return std::make_unique<Branch>('L', trace); });
    schema.add_element("R", [&] { return std::make_unique<Branch>('R', trace); });
    schema.add_element("D", [] { return std::make_unique<s7::Adder>(std::vector<double>{1, -1}); });
    schema.connect("producer", 0, "L", 0);
    schema.connect("producer", 0, "R", 0);
    schema.connect("L", 0, "D", 0);
    schema.connect("R", 0, "D", 1);

    schema.set_causal_order({"producer", "L", "D", "R"});
    bool rejected = false;
    try {
        static_cast<void>(s7::Compiler::compile(schema));
    } catch (const std::invalid_argument& error) {
        rejected = std::string_view(error.what()).find("causal_order violates dependency 'R' -> 'D'") != std::string_view::npos;
    }
    require(rejected, "Join scheduled ahead of a producer was accepted");

    const std::string branches = order == "AB" ? "LR" : "RL";
    schema.set_causal_order({"producer", branches.substr(0, 1), branches.substr(1, 1), "D"});
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    constexpr std::array<double, 4> inputs{2, -1, 0, 3};
    constexpr std::array<std::array<double, 3>, 4> outputs{{
        {4, 5, -1}, {-2, 2, -4}, {0, 3, -3}, {6, 6, 0}
    }};
    for (std::size_t index = 0; index < inputs.size(); ++index) {
        sample = inputs[index]; // Held until the step and boundary reads finish.
        trace.clear();
        runtime.step();
        const std::array actual{
            runtime.real_output_of("L"), runtime.real_output_of("R"), runtime.real_output_of("D")
        };
        require(trace == branches && actual == outputs[index],
                std::format("feedthrough {} step {}: wrong branch order or outputs", branches, index + 1));
        std::cout << std::format("feedthrough {} step {}: published ({}, {}, {})\n",
                                 trace, index + 1, actual[0], actual[1], actual[2]);
    }

    schema.connect("R", 0, "L", 0);
    const auto invalid = s7::Validator::validate(schema);
    const std::string duplicate_driver = "Input port 0 of 'L' has multiple drivers.";
    require(std::ranges::find(invalid.errors, duplicate_driver) != invalid.errors.end(),
            "Input with two compatible drivers was accepted");
}

} // namespace

int main(int argc, char** argv) try {
    require(argc == 2, "Specify memory activation order AB or BA");
    const std::string_view order = argv[1];
    require(order == "AB" || order == "BA", "Unknown memory activation order");
    check_memory_fixture(Fixture::peers, order);
    check_memory_fixture(Fixture::delays, order);
    check_in_place_control(order);
    check_feedthrough(order);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
