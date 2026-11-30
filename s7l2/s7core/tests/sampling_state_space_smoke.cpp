// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

// Quantizer, SampleHold, StateSpace and KalmanFilter through the production
// registry and runtime, against fixtures from independent published
// implementations (tools/gen_element_reference_fixtures.py): the uniform
// quantizer characteristic and MathWorks' uencode example, scipy.signal.dlsim,
// and filterpy's KalmanFilter. SampleHold is checked against its definition
// sample by sample. Refusals and the causal-memory contract are checked too.

#include <s7/core.hpp>
#include <s7/json_parse.hpp>

#include <cmath>
#include <fstream>
#include <iostream>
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
class Sequence final : public s7::Element {
public:
    explicit Sequence(std::vector<std::vector<double>> rows) : Element("Sequence", true), rows_(std::move(rows))
    {
        values_.assign(rows_.empty() ? 1 : rows_.front().size(), 0.0);
        for (std::size_t i = 0; i < values_.size(); ++i) register_output(i, "out" + std::to_string(i), s7::SignalType::F64, &values_[i]);
    }
    void step() override
    {
        const auto& row = rows_.at(next_++);
        for (std::size_t i = 0; i < values_.size(); ++i) values_[i] = row[i]; // the ports point into values_
    }

private:
    std::vector<std::vector<double>> rows_;
    std::vector<double> values_;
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
std::vector<std::vector<double>> run(const std::string& type, json::object params, const std::vector<std::vector<double>>& inputs,
                                     std::size_t outputs)
{
    s7::Schema schema{"under_test"};
    schema.set_rate(s7::Rate::from_hz(1));
    schema.add_element("source", [inputs] { return std::make_unique<Sequence>(inputs); });
    add(schema, "element", type, std::move(params));
    for (std::size_t port = 0; port < inputs.front().size(); ++port) schema.connect("source", port, "element", port);
    s7::NodeRuntime runtime{s7::Compiler::compile(schema)};
    std::vector<std::vector<double>> out;
    for (std::size_t n = 0; n < inputs.size(); ++n) {
        runtime.step();
        auto& row = out.emplace_back();
        for (std::size_t port = 0; port < outputs; ++port) row.push_back(runtime.real_output_of("element", port));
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

} // namespace

int main()
try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    const auto f = fixture();
    quantizer(f.at("quantizer").as_array());
    sample_hold();
    state_space(f.at("state_space").as_array());
    kalman(f.at("kalman").as_array());
    std::cout << "sampling and state-space elements: OK\n";
    return 0;
} catch (const std::exception& ex) {
    std::cerr << "sampling_state_space_smoke: " << ex.what() << '\n';
    return 1;
}
