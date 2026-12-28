// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Quantizer, SampleHold, StateSpace and KalmanFilter through the production
// registry and runtime, against fixtures from independent published
// implementations (tools/gen_element_reference_fixtures.py): the uniform
// quantizer characteristic and MathWorks' uencode example, scipy.signal.dlsim,
// and filterpy's KalmanFilter. SampleHold is checked against its definition
// sample by sample. Refusals and the causal-memory contract are checked too.

#include <s7/core.hpp>
#include <s7/fractional_delay.hpp>
#include <s7/json_parse.hpp>
#include <s7/signal_values.hpp>
#include <s7/state_space.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace json = boost::json;

void require(const bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
}

json::object fixture()
{
    std::ifstream in(S7_ELEMENT_REFERENCE_FIXTURE);
    std::stringstream text;
    text << in.rdbuf();
    return s7::parse_json(text.str()).as_object();
}

// Plays back one column per output port, one row per step (test-only source).
template <s7::SignalType Type>
class Sequence final : public s7::Element {
public:
    using Real = s7::signal_storage_t<Type>;
    explicit Sequence(std::vector<std::vector<Real>> rows) : Element("Sequence", true), rows_(std::move(rows))
    {
        values_.resize(rows_.empty() ? 1 : rows_.front().size());
        for (std::size_t i = 0; i < values_.size(); ++i) register_output(i, "out" + std::to_string(i), Type, &values_[i]);
    }
    void step() override
    {
        const auto& row = rows_.at(next_++);
        for (std::size_t i = 0; i < values_.size(); ++i) values_[i] = row[i]; // the ports point into values_
    }

private:
    std::vector<std::vector<Real>> rows_;
    std::vector<Real> values_;
    std::size_t next_{};
};

std::vector<std::vector<double>> rows_of(const json::value& value)
{
    std::vector<std::vector<double>> rows;
    for (const auto& row : value.as_array()) {
        auto& out = rows.emplace_back();
        if (row.is_array()) {
            for (const auto& v : row.as_array()) out.push_back(v.to_number<double>());
        } else {
            out.push_back(row.to_number<double>());
        }
    }
    return rows;
}

void add(s7::Schema& schema, const std::string& id, const std::string& type, json::object params)
{
    const auto* descriptor = s7::ElementRegistry::instance().find(type);
    require(descriptor != nullptr, "registered: " + type);
    schema.add_element(s7::make_element_spec(id, *descriptor, std::move(params)));
}

// Runs `element` fed by a Sequence of `inputs` (one port per column) and
// returns its outputs after each step, `outputs` ports wide.
template <s7::SignalType Type = s7::SignalType::F64>
std::vector<std::vector<s7::signal_storage_t<Type>>> run(const std::string& type, json::object params,
    const std::vector<std::vector<s7::signal_storage_t<Type>>>& inputs, std::size_t outputs)
{
    s7::Schema schema{"under_test"};
    schema.set_rate(s7::Rate::from_hz(1));
    schema.add_element("source", [inputs] { return std::make_unique<Sequence<Type>>(inputs); });
    add(schema, "element", type, std::move(params));
    for (std::size_t port = 0; port < inputs.front().size(); ++port) schema.connect("source", port, "element", port);
    s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
    std::vector<std::vector<s7::signal_storage_t<Type>>> out;
    for (std::size_t n = 0; n < inputs.size(); ++n) {
        runtime.step();
        auto& row = out.emplace_back();
        for (std::size_t port = 0; port < outputs; ++port) row.push_back(runtime.output_of<Type>("element", port));
    }
    return out;
}

void quantizer(const json::array& cases)
{
    std::size_t checked = 0;
    for (const auto& value : cases) {
        const auto& c = value.as_object();
        json::object params{{"characteristic", c.at("characteristic")}};
        if (const auto* step = c.if_contains("step")) params["step"] = *step;
        else {
            params["bits"] = c.at("bits");
            params["full_scale"] = c.at("full_scale");
        }
        std::vector<std::vector<double>> inputs;
        for (const auto& x : c.at("input").as_array()) inputs.push_back({x.to_number<double>()});
        const auto out = run("Quantizer", params, inputs, 1);
        const auto& expected = c.at("output").as_array();
        for (std::size_t n = 0; n < out.size(); ++n) {
            require(std::abs(out[n][0] - expected[n].to_number<double>()) <= 1e-12,
                    "Quantizer " + json::serialize(params) + " sample " + std::to_string(n) + ": " + std::to_string(out[n][0]) +
                        " != " + std::to_string(expected[n].to_number<double>()));
            ++checked;
        }
    }
    // Refusals: a zero step; a non-finite input.
    bool refused = false;
    try {
        static_cast<void>(run("Quantizer", {{"step", 0.0}}, {{0.0}}, 1));
    } catch (const std::exception&) {
        refused = true;
    }
    require(refused, "a Quantizer step of zero is refused");
    refused = false;
    try {
        static_cast<void>(run("Quantizer", {{"step", 0.1}}, {{std::nan("")}}, 1));
    } catch (const std::domain_error&) {
        refused = true;
    }
    require(refused, "a non-finite input faults the Quantizer");
    std::cout << "Quantizer: " << checked << " samples match the reference characteristic and uencode\n";
}

void sample_hold()
{
    // Definition: rising_edge takes the input when the trigger rises above
    // 0.5 (low before the first step); track follows while high.
    const std::vector<double> in{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    const std::vector<double> trigger{1, 1, 0, 0, 1, 0.5, 0.6, 0, 1, 1};
    std::vector<std::vector<double>> inputs;
    for (std::size_t n = 0; n < in.size(); ++n) inputs.push_back({in[n], trigger[n]});
    const auto edge = run("SampleHold", {{"mode", "rising_edge"}, {"initial_value", -1}}, inputs, 1);
    const auto track = run("SampleHold", {{"mode", "track"}, {"initial_value", -1}}, inputs, 1);
    const std::vector<double> expected_edge{1, 1, 1, 1, 5, 5, 7, 7, 9, 9};
    const std::vector<double> expected_track{1, 2, 2, 2, 5, 5, 7, 7, 9, 10};
    for (std::size_t n = 0; n < in.size(); ++n) {
        require(edge[n][0] == expected_edge[n], "SampleHold rising_edge step " + std::to_string(n));
        require(track[n][0] == expected_track[n], "SampleHold track step " + std::to_string(n));
    }
    // A trigger that stays low keeps the initial value.
    const auto low = run("SampleHold", {{"initial_value", 3}}, {{9, 0}, {8, 0}}, 1);
    require(low[0][0] == 3 && low[1][0] == 3, "SampleHold holds initial_value until the first rising edge");
    std::cout << "SampleHold: rising_edge and track match the definition\n";
}

void state_space(const json::array& cases)
{
    for (const auto& value : cases) {
        const auto& c = value.as_object();
        const auto inputs = rows_of(c.at("input"));
        const auto expected = rows_of(c.at("output"));
        json::object params{{"A", c.at("A")}, {"B", c.at("B")}, {"C", c.at("C")}, {"initial_state", c.at("initial_state")}};
        if (const auto* d = c.if_contains("D")) params["D"] = *d;
        json::array in_names, out_names;
        for (std::size_t i = 0; i < inputs.front().size(); ++i) in_names.push_back(json::string("u" + std::to_string(i)));
        for (std::size_t i = 0; i < expected.front().size(); ++i) out_names.push_back(json::string("y" + std::to_string(i)));
        params["input_names"] = in_names;
        params["output_names"] = out_names;
        const auto out = run("StateSpace", params, inputs, expected.front().size());
        double worst = 0;
        for (std::size_t n = 0; n < out.size(); ++n) {
            for (std::size_t j = 0; j < out[n].size(); ++j) worst = std::max(worst, std::abs(out[n][j] - expected[n][j]));
        }
        require(worst <= 1e-12, "StateSpace '" + std::string(c.at("name").as_string()) + "' differs from dlsim by " + std::to_string(worst));
        std::cout << "StateSpace '" << c.at("name").as_string() << "': max |S7 - dlsim| = " << worst << '\n';
    }
    // D = 0 is causal memory: a feedback loop through it is valid
    // (x[n+1] = 0.5 x[n] + 0.5 u[n] with u = 1 - x: x settles at 0.5).
    s7::Schema loop{"loop"};
    loop.set_rate(s7::Rate::from_hz(1));
    add(loop, "one", "Constant", {{"value", 1.0}});
    add(loop, "error", "Adder", {{"weights", json::array{1, -1}}});
    add(loop, "plant", "StateSpace", {{"A", json::array{json::array{0.5}}}, {"B", json::array{json::array{0.5}}}, {"C", json::array{json::array{1.0}}}});
    loop.connect("one", 0, "error", 0);
    loop.connect("plant", 0, "error", 1);
    loop.connect("error", 0, "plant", 0);
    require(s7::Validator::validate(loop).ok(), "a loop through a D = 0 StateSpace is valid");
    s7::NodeRuntime runtime{s7::Compiler::compile(loop)};
    double x = 0; // x[n+1] = 0.5 x + 0.5 (1 - x) = 0.5
    for (int n = 0; n < 5; ++n) {
        runtime.step();
        require(std::abs(runtime.real_output_of("plant") - x) < 1e-15, "loop through StateSpace step " + std::to_string(n));
        x = 0.5 * x + 0.5 * (1 - x);
    }
    // A loop through a StateSpace with D != 0 has no causal memory: refused.
    s7::Schema algebraic{"algebraic"};
    algebraic.set_rate(s7::Rate::from_hz(1));
    add(algebraic, "plant", "StateSpace", {{"A", json::array{json::array{0.5}}}, {"B", json::array{json::array{1.0}}},
                                           {"C", json::array{json::array{1.0}}}, {"D", json::array{json::array{0.5}}}});
    add(algebraic, "gain", "Gain", {{"factor", -1.0}});
    algebraic.connect("plant", 0, "gain", 0);
    algebraic.connect("gain", 0, "plant", 0);
    require(!s7::Validator::validate(algebraic).ok(), "a loop through a direct-feedthrough StateSpace is refused");
    // Shape errors are refused when the element is created.
    bool refused = false;
    try {
        static_cast<void>(run("StateSpace", {{"A", json::array{json::array{1, 0}}}, {"B", json::array{json::array{1}}},
                                             {"C", json::array{json::array{1}}}}, {{0.0}}, 1));
    } catch (const std::exception&) {
        refused = true;
    }
    require(refused, "a non-square A is refused");
    std::cout << "StateSpace: causal memory with D = 0, direct feedthrough otherwise, shapes checked\n";
}

void kalman(const json::array& cases)
{
    for (const auto& value : cases) {
        const auto& c = value.as_object();
        const auto z = rows_of(c.at("measurements"));
        const auto estimates = rows_of(c.at("estimates"));
        const auto variances = rows_of(c.at("variances"));
        const std::size_t n = estimates.front().size();
        json::array names;
        for (std::size_t i = 0; i < n; ++i) names.push_back(json::string("x" + std::to_string(i)));
        for (std::size_t i = 0; i < n; ++i) names.push_back(json::string("var" + std::to_string(i)));
        json::object params{{"A", c.at("A")}, {"H", c.at("H")}, {"Q", c.at("Q")}, {"R", c.at("R")},
                            {"initial_state", c.at("initial_state")}, {"initial_covariance", c.at("initial_covariance")},
                            {"measurement_names", json::array{"z"}}, {"output_names", names}};
        const auto out = run("KalmanFilter", params, z, 2 * n);
        double worst = 0;
        for (std::size_t k = 0; k < out.size(); ++k) {
            for (std::size_t i = 0; i < n; ++i) {
                worst = std::max(worst, std::abs(out[k][i] - estimates[k][i]) / std::max(1.0, std::abs(estimates[k][i])));
                worst = std::max(worst, std::abs(out[k][n + i] - variances[k][i]) / std::max(1.0, std::abs(variances[k][i])));
            }
        }
        require(worst <= 1e-10, "KalmanFilter '" + std::string(c.at("name").as_string()) + "' differs from filterpy by " + std::to_string(worst));
        std::cout << "KalmanFilter '" << c.at("name").as_string() << "': max relative |S7 - filterpy| = " << worst << '\n';
    }
    bool refused = false;
    try {
        static_cast<void>(run("KalmanFilter", {{"R", json::array{json::array{0.0}}}, {"initial_covariance", json::array{json::array{0.0}}}},
                              {{1.0}}, 2));
    } catch (const std::domain_error&) {
        refused = true;
    }
    require(refused, "a singular innovation covariance (R = 0 and P = 0) faults");
    std::cout << "KalmanFilter: matches filterpy; a singular innovation covariance faults\n";
}

constexpr auto wide = s7::SignalType::F128;
using Wide = s7::signal_storage_t<wide>;
constexpr auto small = "8.2718061255302767487140869206996285356581211090087890625e-25"; // 2^-80
constexpr auto one_plus_small = "1.00000000000000000000000082718061255302767487140869206996285356581211090087890625";

json::array scalar_matrix(json::value value)
{
    return {json::array{std::move(value)}};
}

void wide_sampling()
{
    const auto delta = s7::math::ldexp(Wide{1}, -80);
    const auto large_integer = s7::math::ldexp(Wide{1}, 112) + 1;
    const auto uniform = run<wide>("Quantizer", {{"type", "F128"}, {"step", one_plus_small}}, {{1}, {-1}}, 1);
    require(uniform[0][0] == 1 + delta && uniform[1][0] == -1 - delta, "F128 quantizer narrowed its step");
    const auto bounded = run<wide>("Quantizer", {{"type", "F128"}, {"bits", 2}, {"full_scale", one_plus_small}}, {{2}}, 1);
    require(bounded[0][0] == (1 + delta) / 2, "F128 quantizer narrowed its full scale");
    const auto ties = run<wide>("Quantizer", {{"type", "F128"}, {"step", 1}},
                                {{large_integer}, {-large_integer}, {Wide{0.5}}, {-Wide{0.5}}}, 1);
    require(ties[0][0] == large_integer && ties[1][0] == -large_integer && ties[2][0] == 1 && ties[3][0] == 0,
            "F128 mid-tread rounding changed an integral index or a half-step tie");
    const auto rising_levels = run<wide>("Quantizer",
        {{"type", "F128"}, {"characteristic", "mid_rise"}, {"step", one_plus_small}},
        {{1}, {1 + delta}}, 1);
    require(rising_levels[0][0] == (1 + delta)/2 && rising_levels[1][0] == 3*(1 + delta)/2,
            "F128 mid-rise levels distinguish samples at the exact step boundary");

    json::object params{{"type", "F128"}, {"threshold", one_plus_small}, {"initial_value", small}};
    const std::vector<std::vector<Wide>> inputs{{4, 1 + delta}, {1 + delta, 1 + 2*delta}, {1 + 2*delta, 1 + 2*delta}};
    const auto rising = run<wide>("SampleHold", params, inputs, 1);
    params["mode"] = "track";
    const auto track = run<wide>("SampleHold", params, inputs, 1);
    require(rising == std::vector<std::vector<Wide>>{{delta}, {1 + delta}, {1 + delta}} &&
            track == std::vector<std::vector<Wide>>{{delta}, {1 + delta}, {1 + 2*delta}},
            "F128 sample/hold lost its exact threshold or held value");
}

void wide_fractional_delay()
{
    constexpr auto complex = s7::SignalType::C128;
    using Pair = s7::signal_storage_t<complex>;
    const auto delta = s7::math::ldexp(Wide{1}, -80);
    s7::Schema schema{"wide_fractional_delay"};
    schema.set_rate(s7::Rate::from_hz(1));
    add(schema, "offset", "Constant", {{"type", "F128"}, {"value", s7::format_binary128(Wide{0.5} + delta)}});
    add(schema, "real", "Constant", {{"type", "F128"}, {"value", 2}});
    add(schema, "complex", "Constant", {{"type", "C128"}, {"value", json::array{2, -2}}});
    add(schema, "real_delay", "FractionalDelay", {{"max_samples", 1}});
    add(schema, "complex_delay", "FractionalDelay", {{"type", "C128"}, {"max_samples", 1},
        {"initial_value", json::array{one_plus_small, "-" + std::string(one_plus_small)}}});
    schema.connect("real", 0, "real_delay", 0);
    schema.connect("complex", 0, "complex_delay", 0);
    schema.connect("offset", 0, "real_delay", 1);
    schema.connect("offset", 0, "complex_delay", 1);
    s7::NodeRuntime runtime(s7::Compiler::compile(schema));
    runtime.step();
    const auto expected = Wide{1.5} - delta/2;
    require(runtime.output_of<wide>("real_delay") == 1 - 2*delta &&
            runtime.output_of<complex>("complex_delay") == Pair{expected, -expected},
            "Binary128 delay narrowed the control, interpolation or prehistory");
    runtime.step();
    require(runtime.output_of<wide>("real_delay") == 2 &&
            runtime.output_of<complex>("complex_delay") == Pair{2, -2}, "Binary128 delay history changed the constant input");

    const Wide input = 1;
    const Wide offset = 1 + delta;
    s7::FractionalDelayT<wide> delay(1);
    const std::array bindings{s7::bind_input<wide>(input), s7::bind_input<wide>(offset)};
    delay.bind_inputs(bindings);
    bool rejected = false;
    try {
        delay.step();
    } catch (const std::domain_error&) {
        rejected = true;
    }
    require(rejected, "F128 delay rounded an out-of-range offset down to its maximum");
}

void wide_state_space()
{
    const auto delta = s7::math::ldexp(Wide{1}, -80);
    const std::vector<std::vector<Wide>> inputs{{1}, {1}, {1}};
    json::object params{{"type", "F128"}, {"A", json::array{json::array{one_plus_small, 0}, json::array{0, 1}}},
                        {"B", json::array{json::array{small}, json::array{0}}},
                        {"C", json::array{json::array{1, -1}}}, {"initial_state", json::array{one_plus_small, 1}}};
    // x0 starts δ above one and gains 2δ per update at this precision. x1 stays at one.
    const auto staged = run<wide>("StateSpace", params, inputs, 1);
    require(staged == std::vector<std::vector<Wide>>{{delta}, {3*delta}, {5*delta}},
            "F128 state-space lost matrix or initial-state precision at the causal publication boundary");
    params["D"] = scalar_matrix(small);
    const auto direct = run<wide>("StateSpace", params, inputs, 1);
    require(direct == std::vector<std::vector<Wide>>{{2*delta}, {4*delta}, {6*delta}},
            "F128 state-space lost direct feedthrough precision");

    params["D"] = scalar_matrix("1e-4000");
    s7::Schema loop{"wide_feedthrough"};
    loop.set_rate(s7::Rate::from_hz(1));
    add(loop, "plant", "StateSpace", params);
    loop.connect("plant", 0, "plant", 0);
    const auto validation = s7::Validator::validate(loop);
    require(!validation.ok() && std::ranges::any_of(validation.errors, [](const auto& error) {
                return error.find("without causal memory") != std::string::npos;
            }), "A nonzero F128 D below the F64 range must still make a loop noncausal");
}

void wide_kalman()
{
    const auto delta = s7::math::ldexp(Wide{1}, -80);
    const auto half = json::string(s7::format_binary128(delta/2));
    json::object params{{"type", "F128"}, {"Q", scalar_matrix(half)},
                        {"R", scalar_matrix(small)}, {"initial_covariance", scalar_matrix(small)},
                        {"initial_state", json::array{one_plus_small}}};
    // With A = H = 1, P = R = δ and Q = δ/2, the prior variance stays δ
    // and the posterior mean moves halfway to the measurement each step.
    const auto outputs = run<wide>("KalmanFilter", params, {{1 + 3*delta}, {1 + 3*delta}}, 2);
    require(outputs == std::vector<std::vector<Wide>>{{1 + 2*delta, delta/2}, {1 + 5*delta/2, delta/2}},
            "F128 Kalman update or prediction lost low bits");

    // H swaps and scales the observations. S is diagonal with entries 8δ, 4δ,
    // so the off-diagonal gains are 1/2 and 1/4 in the two respective rows.
    const auto twice = s7::format_binary128(2*delta);
    const auto four_times = s7::format_binary128(4*delta);
    json::object two_state{{"type", "F128"}, {"A", json::array{json::array{1, 0}, json::array{0, 1}}},
                           {"H", json::array{json::array{0, 2}, json::array{1, 0}}},
                           {"Q", json::array{json::array{0, 0}, json::array{0, 0}}},
                           {"R", json::array{json::array{four_times, 0}, json::array{0, twice}}},
                           {"initial_covariance", json::array{json::array{twice, 0}, json::array{0, small}}},
                           {"initial_state", json::array{one_plus_small, 1}},
                           {"measurement_names", json::array{"z0", "z1"}},
                           {"output_names", json::array{"x0", "x1", "var0", "var1"}}};
    const auto coupled = run<wide>("KalmanFilter", two_state, {{2 + 4*delta, 1 + 3*delta}}, 4);
    require(coupled[0] == std::vector<Wide>{1 + 2*delta, 1 + delta, delta, delta/2},
            "F128 Kalman solved the multi-measurement gain in the wrong orientation");

    const auto tiny = std::numeric_limits<Wide>::denorm_min() * Wide{1024};
    const auto tiny_text = json::string(s7::format_binary128(tiny));
    params = {{"type", "F128"}, {"R", scalar_matrix(tiny_text)},
              {"initial_covariance", scalar_matrix(tiny_text)}};
    const auto subnormal = run<wide>("KalmanFilter", params, {{2}}, 2);
    require(subnormal[0][0] == 1 && subnormal[0][1] == tiny/2, "F128 Kalman gain failed on a subnormal covariance");

    params["R"] = scalar_matrix(0);
    params["initial_covariance"] = scalar_matrix(0);
    bool rejected = false;
    try {
        static_cast<void>(run<wide>("KalmanFilter", params, {{2}}, 2));
    } catch (const std::domain_error& error) {
        rejected = std::string_view(error.what()).find("is singular") != std::string_view::npos;
    }
    require(rejected, "F128 Kalman must fault on a singular innovation covariance");
}

void wide_prediction_failures()
{
    using Matrix = s7::MatrixT<Wide>;
    const Matrix one{1, 1, {1}}, two{1, 1, {2}}, four{1, 1, {4}}, zero{1, 1, {0}};
    Wide value = std::numeric_limits<Wide>::max();
    const std::array binding{s7::bind_input<wide>(value)};

    s7::StateSpaceT<wide> model(one, one, two, std::nullopt, {}, {"u"}, {"y"});
    model.bind_inputs(binding);
    bool rejected = false;
    try {
        model.step();
    } catch (const std::domain_error& error) {
        rejected = std::string_view(error.what()).find("output became non-finite") != std::string_view::npos;
    }
    require(rejected && model.state()[0] == 0 && s7::bound_value<wide>(model.outputs()[0]) == 0,
            "A failed F128 state-space output partially advanced its state");
    value = 2;
    model.step();
    require(model.state()[0] == 2 && s7::bound_value<wide>(model.outputs()[0]) == 4,
            "F128 state-space retry started from an advanced state");

    s7::KalmanFilterT<wide> estimator(four, one, zero, one, {}, one, {"z"}, {"estimate", "variance"});
    estimator.bind_inputs(binding);
    value = std::numeric_limits<Wide>::max();
    rejected = false;
    try {
        estimator.step();
    } catch (const std::domain_error& error) {
        rejected = std::string_view(error.what()).find("estimate became non-finite") != std::string_view::npos;
    }
    require(rejected && estimator.covariance()(0, 0) == 1 && estimator.gain()(0, 0) == 0 &&
            s7::bound_value<wide>(estimator.outputs()[0]) == 0 && s7::bound_value<wide>(estimator.outputs()[1]) == 1,
            "A failed F128 Kalman prediction partially published an update");
    value = 2;
    estimator.step();
    require(estimator.covariance()(0, 0) == 8 && estimator.gain()(0, 0) == Wide{0.5} &&
            s7::bound_value<wide>(estimator.outputs()[0]) == 1 && s7::bound_value<wide>(estimator.outputs()[1]) == Wide{0.5},
            "F128 Kalman retry started from a modified prior");
}

} // namespace

int main()
try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    const auto f = fixture();
    quantizer(f.at("quantizer").as_array());
    sample_hold();
    state_space(f.at("state_space").as_array());
    kalman(f.at("kalman").as_array());
    wide_sampling();
    wide_fractional_delay();
    wide_state_space();
    wide_kalman();
    wide_prediction_failures();
    std::cout << "sampling and state-space elements: OK\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "sampling_state_space_smoke: " << ex.what() << '\n';
    return 1;
}
