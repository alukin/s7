// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Resampler and rate domains (doc/S7_Sample_Rate_Model.md section 8.3):
// interpolation orders are exact on signals they reproduce, the anti-aliasing
// filter passes the passband and rejects the stopband, domains step on the
// exact rational schedule, and feedback across domains is rejected.

#include <s7/builtin_element_registry.hpp>
#include <s7/core.hpp>
#include <s7/element_registry.hpp>
#include <s7/resampler.hpp>
#include <limits>

#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <numbers>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string errors(const s7::Schema& schema) {
    std::string text;
    for (const auto& error : s7::Validator::validate(schema).errors) text += error + "\n";
    return text;
}

// Drives a standalone Resampler as the runtime would: before output sample j
// the input domain has taken every sample at or before j's time.
std::vector<double> resample(int order, s7::Rate in, s7::Rate out, const std::function<double(std::uint64_t)>& signal,
                             std::uint64_t outputs, std::size_t* delay = nullptr) {
    s7::Resampler resampler(order);
    double input = 0;
    const s7::InputBinding binding = &input;
    resampler.bind_inputs(std::span(&binding, 1));
    resampler.adopt_rate(out);
    resampler.adopt_input_rate(in);
    if (delay) *delay = resampler.filter_delay();
    std::vector<double> result;
    std::uint64_t taken = 0;
    for (std::uint64_t j = 0; j < outputs; ++j) {
        for (const auto need = s7::resampling::samples_through(j, in, out); taken < need; ++taken) {
            input = signal(taken);
            resampler.capture_input();
        }
        resampler.step();
        result.push_back(*static_cast<const double*>(resampler.outputs()[0]));
    }
    return result;
}

void interpolation_orders() {
    const auto in = s7::Rate::from_hz(1), out = s7::Rate::from_hz(3);
    // Order 0 holds the latest input sample at or before each output time.
    const auto held = resample(0, in, out, [](std::uint64_t i) { return 10.0 * i; }, 12);
    for (std::uint64_t j = 0; j < held.size(); ++j) require(held[j] == 10.0 * (j / 3), "Order 0 sample and hold");
    // Order 1 is exact on a line, one input period late; before that it holds x[0].
    const auto line = resample(1, in, out, [](std::uint64_t i) { return 2.0 * i + 1; }, 12);
    for (std::uint64_t j = 0; j < line.size(); ++j) {
        const double p = j / 3.0 - 1;
        require(std::abs(line[j] - (p < 0 ? 1.0 : 2 * p + 1)) < 1e-12, "Order 1 interpolates a line one period late");
    }
    // Order 2 is exact on a parabola once three samples exist.
    const auto parabola = resample(2, in, out, [](std::uint64_t i) { return 1.0 * i * i; }, 15);
    for (std::uint64_t j = 6; j < parabola.size(); ++j) {
        const double p = j / 3.0 - 1;
        require(std::abs(parabola[j] - p * p) < 1e-12, "Order 2 interpolates a parabola one period late");
    }
    // A rational 3/2 ratio, exactly.
    const auto rational = resample(1, s7::Rate::from_hz(2), out, [](std::uint64_t i) { return 0.5 * i; }, 30);
    for (std::uint64_t j = 3; j < rational.size(); ++j) {
        const double p = j * 2.0 / 3.0 - 1;
        require(std::abs(rational[j] - 0.5 * p) < 1e-12, "Order 1 at a 2:3 ratio");
    }
    // Interpolation never reads past the input received: causal at any order.
    for (int order : {0, 1, 2}) static_cast<void>(resample(order, s7::Rate::from_hz(7), s7::Rate::from_hz(5), [](auto i) { return i; }, 50));
}

void anti_aliasing() {
    // At 2:1 and 60 dB the estimate is 74 taps, rounded up to 75.
    require(s7::resampling::design_anti_aliasing({2, 1}, {1, 1}, 60, 75).size() == 75,
            "Odd filter cap should admit the designed kernel");
    bool refused = false;
    try { static_cast<void>(s7::resampling::design_anti_aliasing({2, 1}, {1, 1}, 60, 74)); }
    catch (const std::invalid_argument&) { refused = true; }
    require(refused, "Resampler exceeded the even filter cap");
    const auto in = s7::Rate::from_hz(8000), out = s7::Rate::from_hz(1000);
    std::size_t delay = 0;
    const auto tone = [](double hz) {
        return [hz](std::uint64_t i) { return std::sin(2 * std::numbers::pi * hz * i / 8000.0); };
    };
    // 100 Hz is in the passband (below 400 Hz): unit gain, delayed by the filter.
    const auto pass = resample(0, in, out, tone(100), 400, &delay);
    require(delay > 0, "Lowering the rate adds the filter's group delay");
    double error = 0;
    for (std::uint64_t j = 100; j < pass.size(); ++j) {
        const double expected = std::sin(2 * std::numbers::pi * 100 * (j * 8.0 - static_cast<double>(delay)) / 8000.0);
        error = std::max(error, std::abs(pass[j] - expected));
    }
    require(error < 2e-3, "Passband tone passes with unit gain and the documented delay: " + std::to_string(error));
    // 3 kHz is far above the output Nyquist frequency: rejected by at least 60 dB.
    const auto stop = resample(0, in, out, tone(3000), 400);
    double leak = 0;
    for (std::uint64_t j = 100; j < stop.size(); ++j) leak = std::max(leak, std::abs(stop[j]));
    require(leak < 1e-3, "Stopband tone is rejected: " + std::to_string(leak));
    // Raising the rate needs no anti-aliasing filter.
    s7::Resampler up;
    up.adopt_rate(s7::Rate::from_hz(4000));
    up.adopt_input_rate(s7::Rate::from_hz(1000));
    require(up.filter_delay() == 0, "Raising the rate adds no filter");
}

void batched_history() {
    const auto in = s7::Rate::from_hz(8000), out = s7::Rate::from_hz(1200);
    const auto signal = [](std::uint64_t i) { return std::sin(0.027 * i); };
    const auto expected = resample(2, in, out, signal, 400);
    s7::Resampler resampler(2);
    double input = 0;
    const s7::InputBinding binding = &input;
    resampler.bind_inputs(std::span(&binding, 1));
    resampler.adopt_rate(out);
    resampler.adopt_input_rate(in);
    for (std::size_t batch = 0; batch < 4; ++batch) {
        for (std::size_t i = 0; i < 700; ++i) {
            input = signal(batch * 700 + i);
            resampler.capture_input();
        }
        for (std::size_t j = 0; j < 100; ++j) {
            resampler.step();
            const auto actual = *static_cast<const double*>(resampler.outputs()[0]);
            require(actual == expected[batch * 100 + j], "Resampling changed with batched input or history compaction");
        }
    }
}

// A C++ source pinned at a rate, emitting its own step index.
class Counter final : public s7::Element {
public:
    explicit Counter(s7::Rate rate, bool with_input = false) : Element("Counter", true), rate_(rate) {
        if (with_input) register_input(0, "in", s7::SignalType::F64, nullptr);
        register_output(0, "out", s7::SignalType::F64, &value_);
    }
    void step() override { value_ = static_cast<double>(count_++); }
    [[nodiscard]] std::optional<s7::Rate> declared_rate() const override { return rate_; }
    std::uint64_t count_{};
private:
    s7::Rate rate_;
    double value_{};
};

s7::Schema domains(const s7::Rate input, Counter** counter, int order = 0) {
    auto& registry = s7::ElementRegistry::instance();
    s7::Schema schema("domains");
    schema.set_rate(s7::Rate::from_hz(3)); // the run's rate
    schema.add_element("counter", [input, counter] {
        auto made = std::make_unique<Counter>(input);
        *counter = made.get();
        return made;
    });
    schema.add_element(s7::make_element_spec("resample", *registry.find("Resampler"), {{"order", order}}));
    schema.add_element(s7::make_element_spec("gain", *registry.find("Gain"), {{"factor", 1.0}}));
    schema.connect("counter", 0, "resample", 0);
    schema.connect("resample", 0, "gain", 0);
    return schema;
}

void rate_domains() {
    // 2 Hz counter -> Resampler -> 3 Hz run. Step k (time k/3) holds the
    // counter's latest sample floor(2k/3), and the counter has taken exactly
    // floor(2k/3) + 1 samples.
    Counter* counter = nullptr;
    auto schema = domains(s7::Rate::from_hz(2), &counter);
    require(errors(schema).empty(), "Resampler joins two rate domains: " + errors(schema));
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    std::string unscheduled;
    try { runtime.step(); } catch (const std::logic_error& error) { unscheduled = error.what(); }
    require(unscheduled.find("model-time rate") != std::string::npos, "Domains need a model time to be scheduled");
    require(runtime.step_count() == 0 && counter->count_ == 0, "Unscheduled step changed nothing");
    std::string conflict;
    try { runtime.set_model_time_rate(s7::Rate::from_hz(5)); } catch (const std::invalid_argument& error) { conflict = error.what(); }
    require(conflict.find("conflicts") != std::string::npos, "A model time matching no domain is rejected");
    runtime.set_model_time_rate(s7::Rate::from_hz(3));
    for (std::uint64_t k = 0; k < 30; ++k) {
        runtime.step();
        require(counter->count_ == 2 * k / 3 + 1, "Input domain takes every sample up to the step's time");
        require(runtime.real_output_of("gain") == static_cast<double>(2 * k / 3), "Output holds the latest input sample");
    }
    // Lowering the rate: a 6 Hz counter takes two samples per 3 Hz step.
    Counter* fast = nullptr;
    s7::NodeRuntime down(s7::Compiler::compile(domains(s7::Rate::from_hz(6), &fast, 1)));
    down.set_model_time_rate(s7::Rate::from_hz(3));
    for (std::uint64_t k = 0; k < 20; ++k) {
        down.step();
        require(fast->count_ == 2 * k + 1, "Faster input domain steps twice per run step");
        require(std::isfinite(down.real_output_of("gain")), "Filtered output is finite");
    }
}

void equal_rates_pass_through() {
    auto& registry = s7::ElementRegistry::instance();
    s7::Schema schema("equal");
    schema.set_rate(s7::Rate::from_hz(10));
    schema.add_element(s7::make_element_spec("ramp", *registry.find("ChirpGenerator"), {}));
    schema.add_element(s7::make_element_spec("resample", *registry.find("Resampler"), {{"order", 2}}));
    schema.connect("ramp", 0, "resample", 0);
    const auto graph = s7::Compiler::compile(schema);
    require(graph.domains.size() == 1 && graph.domain_links.empty(), "Equal rates are one domain");
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    for (int n = 0; n < 20; ++n) {
        runtime.step();
        require(runtime.real_output_of("resample") == runtime.real_output_of("ramp"), "Equal rates pass values through unchanged");
    }
}

void feedback_across_domains() {
    // 3 Hz gain -> Resampler -> 2 Hz counter-with-input -> Resampler -> gain: a loop across rates.
    auto& registry = s7::ElementRegistry::instance();
    s7::Schema schema("loop");
    schema.set_rate(s7::Rate::from_hz(3));
    schema.add_element(s7::make_element_spec("sum", *registry.find("Adder"), {}));
    schema.add_element(s7::make_element_spec("one", *registry.find("Constant"), {{"value", 1.0}}));
    schema.add_element(s7::make_element_spec("down", *registry.find("Resampler"), {}));
    schema.add_element("slow", [] { return std::make_unique<Counter>(s7::Rate::from_hz(2), true); });
    schema.add_element(s7::make_element_spec("up", *registry.find("Resampler"), {}));
    schema.add_element(s7::make_element_spec("memory", *registry.find("Delay"), {}));
    schema.connect("one", 0, "sum", 0);
    schema.connect("memory", 0, "sum", 1);
    schema.connect("sum", 0, "down", 0);
    schema.connect("down", 0, "slow", 0);
    schema.connect("slow", 0, "up", 0);
    schema.connect("up", 0, "memory", 0);
    const auto text = errors(schema);
    require(text.find("Feedback across rate domains") != std::string::npos, "Feedback across rate domains is rejected: " + text);
}

// Records every sample of its input.
class Recorder final : public s7::Element {
public:
    Recorder() : Element("Recorder", false) { register_input(0, "in", s7::SignalType::F64, nullptr); }
    void step() override { values.push_back(read_input<double>(0)); }
    std::vector<double> values;
};

void round_trip_domains() {
    // ADR-033: 2 Hz counter -> up to 4 Hz -> gain -> down to 2 Hz, mixed with
    // the direct 2 Hz signal and a Constant both sides share, then down to the
    // 1 Hz run. The 2 Hz rate becomes two domains joined by direct
    // connections; each 1 Hz step takes two samples of each, which must
    // interleave with the 4 Hz domain in time order.
    auto& registry = s7::ElementRegistry::instance();
    Counter* counter = nullptr;
    Recorder* recorder = nullptr;
    s7::Schema schema("round_trip");
    schema.set_rate(s7::Rate::from_hz(1));
    schema.add_element("counter", [&counter] {
        auto made = std::make_unique<Counter>(s7::Rate::from_hz(2));
        counter = made.get();
        return made;
    });
    schema.add_element(s7::make_element_spec("up", *registry.find("Resampler"), {{"output_rate_hz", 4}}));
    schema.add_element(s7::make_element_spec("gain", *registry.find("Gain"), {{"factor", 3.0}}));
    schema.add_element(s7::make_element_spec("down", *registry.find("Resampler"),
                                             {{"output_rate_hz", 2}, {"stopband_attenuation_db", 20}}));
    schema.add_element(s7::make_element_spec("offset", *registry.find("Constant"), {{"value", 100.0}, {"type", "F64"}}));
    schema.add_element(s7::make_element_spec("direct", *registry.find("Adder"), {}));
    schema.add_element(s7::make_element_spec("wet", *registry.find("Adder"), {}));
    schema.add_element(s7::make_element_spec("mix", *registry.find("Adder"), {}));
    schema.add_element("recorder", [&recorder] {
        auto made = std::make_unique<Recorder>();
        recorder = made.get();
        return made;
    });
    schema.add_element(s7::make_element_spec("model", *registry.find("Resampler"), {{"output_rate_hz", 1}}));
    schema.connect("counter", 0, "up", 0);
    schema.connect("up", 0, "gain", 0);
    schema.connect("gain", 0, "down", 0);
    schema.connect("counter", 0, "direct", 0);
    schema.connect("offset", 0, "direct", 1);
    schema.connect("down", 0, "wet", 0);
    schema.connect("offset", 0, "wet", 1);
    schema.connect("direct", 0, "mix", 0);
    schema.connect("wet", 0, "mix", 1);
    schema.connect("mix", 0, "recorder", 0);
    schema.connect("mix", 0, "model", 0);
    require(errors(schema).empty(), "A rate round trip validates: " + errors(schema));
    const auto graph = s7::Compiler::compile(schema);
    require(graph.domains.size() == 4 && graph.domains[0].rate == s7::Rate::from_hz(2) &&
                graph.domains[1].rate == s7::Rate::from_hz(4) && graph.domains[2].rate == s7::Rate::from_hz(2) &&
                graph.domains[3].rate == s7::Rate::from_hz(1),
            "Domains by rate and round-trip depth: 2, 4, 2 and 1 Hz");
    require(graph.domain_of.at("counter") == 0 && graph.domain_of.at("offset") == 0 && graph.domain_of.at("direct") == 0 &&
                graph.domain_of.at("gain") == 1 && graph.domain_of.at("wet") == 2 && graph.domain_of.at("mix") == 2 &&
                graph.domain_of.at("model") == 3,
            "Each element is in the domain of its round-trip depth");
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.set_model_time_rate(s7::Rate::from_hz(1));
    for (int k = 0; k < 40; ++k) runtime.step();
    // Independent reference: hold x[n] = n at 4 Hz, triple it, filter and
    // keep every second sample, holding the first sample before the start.
    const auto taps = s7::resampling::design_anti_aliasing(s7::Rate::from_hz(4), s7::Rate::from_hz(2), 20);
    const auto z = [](std::int64_t i) { return i < 0 ? 0.0 : 3.0 * static_cast<double>(i / 2); };
    require(counter->count_ == 79 && recorder->values.size() == 79, "Each 2 Hz domain took 2k + 1 samples");
    for (std::size_t n = 0; n < recorder->values.size(); ++n) {
        long double filtered = 0;
        for (std::size_t t = 0; t < taps.size(); ++t) filtered += taps[t] * z(2 * static_cast<std::int64_t>(n) - static_cast<std::int64_t>(t));
        const double expected = (static_cast<double>(n) + 100) + (static_cast<double>(filtered) + 100);
        require(std::abs(recorder->values[n] - expected) < 1e-9,
                "Mixed sample " + std::to_string(n) + " is " + std::to_string(recorder->values[n]) + ", expected " + std::to_string(expected));
    }
}

void nested_resampler() {
    // A nested schema at the run's 3 Hz with a 2 Hz counter resampled inside it.
    auto& registry = s7::ElementRegistry::instance();
    Counter* counter = nullptr;
    s7::Schema parent("parent");
    parent.set_rate(s7::Rate::from_hz(3));
    parent.add_element("inner", [&registry, &counter] {
        auto inner = std::make_unique<s7::Schema>("inner");
        inner->set_rate(s7::Rate::from_hz(3));
        inner->add_element("counter", [&counter] {
            auto made = std::make_unique<Counter>(s7::Rate::from_hz(2));
            counter = made.get();
            return made;
        });
        inner->add_element(s7::make_element_spec("resample", *registry.find("Resampler"), {}));
        inner->connect("counter", 0, "resample", 0);
        inner->expose_output("out", s7::SignalType::F64, "resample", 0);
        return inner;
    });
    s7::NodeRuntime runtime(s7::Compiler::compile(parent));
    runtime.set_model_time_rate(s7::Rate::from_hz(3));
    for (std::uint64_t k = 0; k < 12; ++k) {
        runtime.step();
        require(runtime.real_output_of("inner") == static_cast<double>(2 * k / 3), "Nested domains follow the parent's steps");
    }
}
void integer_rate_positions() {
    const auto capture = s7::Rate::reduced(1200000, 1);
    const auto audio = s7::Rate::reduced(48000, 1);
    const auto last_fast_tick = std::numeric_limits<std::uint64_t>::max() / capture.numerator;
    for (const auto tick : {std::uint64_t{0}, std::uint64_t{123}, last_fast_tick, last_fast_tick+1}) {
        require(s7::resampling::samples_through(tick, capture, audio) == tick*25+1,
                "Audio ticks schedule the wrong number of capture samples");
        const auto pos = s7::resampling::input_position(tick, capture, audio);
        require(pos.index == tick*25 && pos.fraction == 0, "Audio sample position changed at integer fast-path boundary");
    }
}
} // namespace

// The precomputed per-domain counter equals the exact general formula for
// integer, fractional and co-prime rates, and keeps the overflow error.
void sample_counter_matches_general() {
    std::mt19937_64 random(20261125);
    const auto check = [](const s7::Rate& rate, const s7::Rate& model, std::uint64_t step) {
        const s7::resampling::SampleCounter counter(rate, model);
        std::uint64_t expected = 0, actual = 0;
        bool expectedThrows = false, actualThrows = false;
        try { expected = s7::resampling::samples_through(step, rate, model); } catch (const std::overflow_error&) { expectedThrows = true; }
        try { actual = counter.samples_through(step); } catch (const std::overflow_error&) { actualThrows = true; }
        require(expectedThrows == actualThrows && (expectedThrows || expected == actual),
                "SampleCounter differs from samples_through at " + rate.to_string() + " / " + model.to_string() +
                ", step " + std::to_string(step));
    };
    const std::vector<s7::Rate> rates{s7::Rate::from_hz(48000), s7::Rate::from_hz(672000), s7::Rate::from_hz(44100),
        s7::Rate::reduced(5, 2), s7::Rate::reduced(1000, 3), s7::Rate::reduced(18446744073709551557ULL, 3),
        s7::Rate::reduced(18446744073709551557ULL, 18446744073709551533ULL), s7::Rate::from_hz(1)};
    for (const auto& rate : rates) {
        for (const auto& model : rates) {
            for (const std::uint64_t step : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{2}, std::uint64_t{999},
                     std::numeric_limits<std::uint64_t>::max() / 3, std::numeric_limits<std::uint64_t>::max() - 1})
                check(rate, model, step);
            for (int i = 0; i < 2000; ++i) check(rate, model, random() >> (random() % 64));
        }
    }
}

// output_rate_hz declares the rate a Resampler converts to: it pins the
// output domain, so the elements after it follow that rate (a decimation stage).
void declared_output_rate() {
    auto& registry = s7::ElementRegistry::instance();
    const auto build = [&](boost::json::object params, const std::string& after, boost::json::object after_params, bool pinned_neighbour) {
        s7::Schema schema("declared");
        schema.set_rate(s7::Rate::from_hz(6)); // the run's rate
        schema.add_element(s7::make_element_spec("source", *registry.find("ChirpGenerator"), {}));
        schema.add_element(s7::make_element_spec("resample", *registry.find("Resampler"), std::move(params)));
        schema.add_element(s7::make_element_spec("after", *registry.find(after), std::move(after_params)));
        schema.connect("source", 0, "resample", 0);
        schema.connect("resample", 0, "after", 0);
        if (pinned_neighbour) {  // a 4 Hz source in the output domain
            schema.add_element("pinned", [] { return std::make_unique<s7::AnalogOscillator>(1, 1, 4.0); });
            schema.add_element(s7::make_element_spec("sum", *registry.find("Adder"), {}));
            schema.connect("after", 0, "sum", 0);
            schema.connect("pinned", 0, "sum", 1);
        }
        return schema;
    };
    const auto gain = boost::json::object{{"factor", 1.0}};
    {   // Declared 3 Hz: two domains, the output side at 3 Hz.
        const auto schema = build({{"output_rate_hz", 3}}, "Gain", gain, false);
        require(errors(schema).empty(), "a declared output rate validates: " + errors(schema));
        const auto graph = s7::Compiler::compile(schema);
        require(graph.rates.at("after") == s7::Rate::from_hz(3) && graph.rates.at("source") == s7::Rate::from_hz(6) &&
                    graph.domains.size() == 2 && !graph.domain_links.empty(),
                "output_rate_hz pins the output domain at 3 Hz");
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        runtime.set_model_time_rate(s7::Rate::from_hz(6));
        for (int k = 0; k < 12; ++k) runtime.step();
    }
    {   // Without it the output side takes the run's rate: one domain, unchanged values.
        const auto graph = s7::Compiler::compile(build({}, "Gain", gain, false));
        require(graph.rates.at("after") == s7::Rate::from_hz(6) && graph.domains.size() == 1, "without output_rate_hz the run's rate applies");
    }
    {   // Equal to the input rate: one domain, a pass-through.
        const auto graph = s7::Compiler::compile(build({{"output_rate_hz", 6}}, "Gain", gain, false));
        require(graph.domains.size() == 1, "an output rate equal to the input rate is one domain");
    }
    {   // A rate-following element after it adopts the declared rate: 2 Hz is
        // valid at 6 Hz but not below half of 3 Hz.
        const auto biquad = boost::json::object{{"frequency_hz", 2}};
        const auto refused = errors(build({{"output_rate_hz", 3}}, "Biquad", biquad, false));
        require(refused.find("frequency_hz = 2 Hz is not below half the rate (1.5 Hz)") != std::string::npos,
                "the element after a declared Resampler follows its rate: " + refused);
        require(errors(build({}, "Biquad", biquad, false)).empty(), "the same Biquad is valid at the run's 6 Hz");
    }
    {   // A neighbour pinned to another rate conflicts with the declared one.
        const auto conflict = errors(build({{"output_rate_hz", 3}}, "Gain", gain, true));
        require(conflict.find("Rate conflict") != std::string::npos, "a conflicting pinned neighbour is reported: " + conflict);
    }
    {   // A zero rate is refused.
        std::string refused;
        try { refused = errors(build({{"output_rate_hz", 0}}, "Gain", gain, false)); }
        catch (const std::exception& error) { refused = error.what(); }
        require(refused.find("output_rate_hz") != std::string::npos, "a zero output rate is refused: " + refused);
    }
}

int main() try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    sample_counter_matches_general();
    interpolation_orders();
    anti_aliasing();
    batched_history();
    rate_domains();
    equal_rates_pass_through();
    feedback_across_domains();
    round_trip_domains();
    nested_resampler();
    integer_rate_positions();
    declared_output_rate();
    std::cout << "Resampler orders, anti-aliasing, rate domain scheduling, pass-through, declared output rates, rate round trips and feedback rules passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
