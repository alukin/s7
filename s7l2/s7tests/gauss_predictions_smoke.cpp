// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "diagram_harness.hpp"

#include <s7/schema_library.hpp>
#include <boost/multiprecision/cpp_dec_float.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace {
// Closed-form references and bounds from docs/SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md.
using Decimal = boost::multiprecision::number<boost::multiprecision::cpp_dec_float<50>,
                                               boost::multiprecision::et_off>;
constexpr std::array<std::size_t, 4> rates{5, 10, 20, 1000};
constexpr std::size_t common_rate = rates.front();
constexpr std::size_t saved_rate = rates.back();
const Decimal epsilon = std::numeric_limits<double>::epsilon();

struct Fixture {
    std::string_view name;
    std::filesystem::path file;
    const char* feedback;
    std::size_t state_count;
    std::array<s7::ProbePoint, 3> probes;
};

const Fixture oscillator{"LC", "2int_osc_gauss.s7diagram", "adder_1", 2,
                         {{{"eulerintegrator_1", 0}, {"eulerintegrator_2", 0}, {"constant_1", 0}}}};
const Fixture decay{"RC", "linear/rc_discharge_gauss.s7diagram", "derivative", 1,
                    {{{"state", 0}, {"source", 0}, {"derivative", 0}}}};

void require(bool ok, const Fixture& fixture, std::size_t hz, std::size_t step, std::string_view message)
{
    if (!ok) throw std::runtime_error(std::format("{} at {} Hz, step {}: {}", fixture.name, hz, step, message));
}

struct Sample {
    std::array<double, 3> values{};
    double residual{};
};

std::vector<Sample> read_trace(const Fixture& fixture, std::size_t hz, std::size_t publications,
                               bool reverse_feedback = false)
{
    auto diagram = s7tests::read_json_object(std::filesystem::path(S7_EXAMPLES_DIR) / fixture.file);
    auto& payload = diagram.at("schema");
    if (reverse_feedback) {
        auto& elements = payload.as_object().at("elements").as_array();
        const auto feedback = std::ranges::find_if(elements, [&](const auto& element) {
            return element.as_object().at("id").as_string() == fixture.feedback;
        });
        require(feedback != elements.end(), fixture, hz, 0, "missing feedback element");
        auto& weight = feedback->as_object().at("params").as_object().at("weights").as_array().at(1);
        require(weight.to_number<double>() == -1, fixture, hz, 0, "unexpected original feedback sign");
        weight = 1;
    }

    if (hz != saved_rate) {
        const double dt = 1.0 / static_cast<double>(hz);
        diagram.at("dt") = dt;
        s7::configure_schema_discretization(payload, dt);
    }
    auto graph = s7::Compiler::compile(s7::SchemaLibraryLoader::build_schema(s7::schema_document_payload(std::move(diagram))));
    const s7::Rate rate{hz, 1};
    require(graph.domains.size() == 1 && graph.domains.front().rate == rate,
            fixture, hz, 0, "unexpected resolved rate");
    require(graph.coupled_regions.size() == 1 &&
            graph.coupled_regions.front().method == s7::CoupledMethod::GaussLegendre2 &&
            graph.coupled_regions.front().states.size() == fixture.state_count,
            fixture, hz, 0, "expected one two-stage Gauss region containing all states");

    s7::NodeRuntime runtime(std::move(graph));
    runtime.set_model_time_rate(rate);
    s7::ObservationService observer(runtime);
    const std::vector<s7::ProbePoint> probes(fixture.probes.begin(), fixture.probes.end());
    const auto period_ns = 1'000'000'000 / static_cast<std::int64_t>(hz);
    std::vector<Sample> trace;
    trace.reserve(publications);
    for (std::size_t step = 1; step <= publications; ++step) {
        runtime.step();
        const auto snapshot = observer.snapshot(probes);
        const auto timestamp = static_cast<std::int64_t>(step) * period_ns;
        require(snapshot.step == step && snapshot.model_time_ns == timestamp && snapshot.samples.size() == probes.size(),
                fixture, hz, step, "inconsistent observation boundary");
        const auto diagnostics = runtime.numerical_diagnostics();
        const auto residual = diagnostics.max_last_normalized_residual;
        require(diagnostics.accepted_steps == step && diagnostics.failed_steps == 0 &&
                std::isfinite(residual) && residual >= 0 && residual <= 1,
                fixture, hz, step, "Gauss sample failed its numerical acceptance contract");
        Sample sample{{}, residual};
        for (std::size_t i = 0; i < probes.size(); ++i) {
            const auto& observed = snapshot.samples[i];
            require(observed.step == step && observed.model_time_ns == timestamp &&
                    observed.element_id == probes[i].element_id && observed.port == probes[i].port,
                    fixture, hz, step, "inconsistent probe sample");
            sample.values[i] = observed.as_real();
            require(std::isfinite(sample.values[i]), fixture, hz, step, "nonfinite probe");
        }
        trace.push_back(sample);
    }
    return trace;
}

struct State {
    Decimal x{};
    Decimal y{};
};

State operator-(const State& a, const State& b) { return {a.x - b.x, a.y - b.y}; }
Decimal norm(const State& value) { return sqrt(value.x * value.x + value.y * value.y); }

Decimal allowance(std::size_t n) { return Decimal("6e-13") * n + Decimal("2e-14"); }

Decimal rotation_angle(const Decimal& h) { return 2 * atan((h / 2) / (1 - h * h / 12)); }

State circle(const Decimal& angle) { return {cos(angle), sin(angle)}; }

Decimal gauss_multiplier(const Decimal& z)
{
    const auto b = 1 + z * z / 12;
    return (b + z / 2) / (b - z / 2);
}

struct Norms {
    Decimal maximum{};
    Decimal sum_squares{};

    void add(const Decimal& error)
    {
        maximum = std::max(maximum, error);
        sum_squares += error * error;
    }
};

struct AlignedState {
    State observed;
    State discrete;
    Decimal budget;
};

struct Comparison {
    std::array<AlignedState, common_rate + 1> aligned;
    Decimal measured_gap{};
    Decimal predicted_gap{};
    Decimal gap_allowance{};
};

struct Metrics {
    Norms discrete;
    Norms continuous;
    Decimal relative_discrete{};
    double max_residual{};

    void compare(Comparison& comparison, const Fixture& fixture, std::size_t hz, std::size_t n,
                 const Sample& sample, const State& actual, const State& exact_discrete, const State& exact_continuous)
    {
        const auto budget = allowance(n);
        const auto discrete_error = norm(actual - exact_discrete);
        const auto continuous_error = norm(actual - exact_continuous);
        if (discrete_error > budget) {
            std::cerr << std::scientific << "Observed (" << actual.x << ", " << actual.y << "), reference ("
                      << exact_discrete.x << ", " << exact_discrete.y << "), error " << discrete_error
                      << ", allowance " << budget << '\n';
            require(false, fixture, hz, n + 1, "discrete state error exceeds the frozen allowance");
        }
        require(continuous_error <= norm(exact_discrete - exact_continuous) + budget,
                fixture, hz, n + 1, "continuous state error exceeds the exact discrete gap plus allowance");
        discrete.add(discrete_error);
        continuous.add(continuous_error);
        relative_discrete = std::max(relative_discrete, discrete_error / norm(exact_discrete));
        max_residual = std::max(max_residual, sample.residual);
        const auto stride = hz / common_rate;
        if (n <= hz && n % stride == 0) comparison.aligned.at(n / stride) = {actual, exact_discrete, budget};
    }

    void print(const Fixture& fixture, std::size_t hz, std::size_t publications) const
    {
        std::cout << fixture.name << " " << hz << " Hz n=0.." << publications - 1
                  << " max_discrete=" << discrete.maximum
                  << " rms_discrete=" << sqrt(discrete.sum_squares / publications)
                  << " max_continuous=" << continuous.maximum
                  << " rms_continuous=" << sqrt(continuous.sum_squares / publications)
                  << " max_relative_discrete=" << relative_discrete << " max_residual=" << max_residual << '\n';
    }
};

Comparison check_oscillator(std::size_t hz, const std::vector<Sample>& trace)
{
    require(trace.front().values == std::array{1.0, 0.0, 0.0}, oscillator, hz, 1, "initial state or source changed");
    const auto h = Decimal(1) / hz;
    const auto theta = rotation_angle(h);
    Comparison comparison;
    Metrics metrics;
    State previous{1, 0};
    Decimal phase{}, max_energy_error{}, max_phase_error{};
    for (std::size_t n = 0; n < trace.size(); ++n) {
        const auto& sample = trace[n];
        const auto [x, y, source] = sample.values;
        const State actual{x, y};
        require(source == 0, oscillator, hz, n + 1, "source must remain zero");
        metrics.compare(comparison, oscillator, hz, n, sample, actual, circle(n * theta), circle(n * h));
        const auto energy_error = abs(actual.x * actual.x + actual.y * actual.y - 1);
        const auto budget = allowance(n);
        require(energy_error <= 2 * budget + budget * budget + 16 * epsilon,
                oscillator, hz, n + 1, "normalized energy drift exceeds the frozen allowance");
        // Unwrap by accumulating the angle between successive state vectors.
        phase += atan2(previous.x * actual.y - previous.y * actual.x, previous.x * actual.x + previous.y * actual.y);
        const auto phase_error = abs(phase - n * theta);
        require(phase_error <= 2 * budget, oscillator, hz, n + 1, "phase deviates from the discrete map");
        previous = actual;
        max_energy_error = std::max(max_energy_error, energy_error);
        max_phase_error = std::max(max_phase_error, phase_error);
    }
    metrics.print(oscillator, hz, trace.size());
    const auto n = trace.size() - 1;
    comparison.measured_gap = n * h - phase;
    comparison.predicted_gap = n * h - n * theta;
    comparison.gap_allowance = 2 * allowance(n);
    std::cout << "LC " << hz << " Hz endpoint=(" << previous.x << ", " << previous.y
              << ") phase_lag=" << comparison.measured_gap << " predicted_lag=" << comparison.predicted_gap
              << " max_phase_error=" << max_phase_error << " max_relative_energy_drift=" << max_energy_error << '\n';
    return comparison;
}

Comparison check_decay(std::size_t hz, const std::vector<Sample>& trace)
{
    require(trace.front().values[0] == 1, decay, hz, 1, "initial capacitor voltage changed");
    const auto h = Decimal(1) / hz;
    const auto ratio = gauss_multiplier(-h);
    Decimal voltage_reference = 1;
    Decimal voltage = 1;
    Decimal power_error{}, power{};
    Comparison comparison;
    Metrics metrics;
    for (std::size_t n = 0; n < trace.size(); ++n) {
        const auto& sample = trace[n];
        const auto [observed, source, derivative] = sample.values;
        require(source == 0, decay, hz, n + 1, "source must remain zero");
        require(observed > 0 && (n == 0 || observed < voltage), decay, hz, n + 1,
                "capacitor voltage must be positive and strictly decreasing");
        voltage = observed;
        metrics.compare(comparison, decay, hz, n, sample, {voltage}, {voltage_reference}, {exp(-h * n)});
        power = voltage * Decimal(derivative);
        const auto balance_error = abs(power + voltage * voltage);
        require(power < 0 && balance_error <= 16 * epsilon, decay, hz, n + 1,
                "capacitor power disagrees with negative resistor dissipation");
        power_error = std::max(power_error, balance_error);
        if (n + 1 < trace.size()) voltage_reference *= ratio;
    }
    const auto n = trace.size() - 1;
    const auto time = n * h;
    const auto budget = allowance(n);
    const auto time_constant = -time / log(voltage);
    require(time_constant >= -time / log(voltage_reference - budget) &&
            time_constant <= -time / log(voltage_reference + budget),
            decay, hz, trace.size(), "time constant exceeds the frozen voltage-derived interval");
    metrics.print(decay, hz, trace.size());
    const auto physical_voltage = exp(-time);
    comparison.measured_gap = voltage - physical_voltage;
    comparison.predicted_gap = voltage_reference - physical_voltage;
    comparison.gap_allowance = budget;
    std::cout << "RC " << hz << " Hz endpoint=" << voltage << " voltage_bias=" << comparison.measured_gap
              << " predicted_bias=" << comparison.predicted_gap << " tau=" << time_constant
              << " predicted_tau=" << -h / log(ratio) << " capacitor_power=" << power
              << " max_power_balance_error=" << power_error << '\n';
    return comparison;
}

void check_refinement(const Fixture& fixture, const std::array<Comparison, rates.size()>& runs)
{
    // For each pair all six compared states share the same physical times.
    // The two runtime timestamps differ by the difference between periods.
    for (std::size_t pair = 0; pair < 2; ++pair) {
        const auto& coarse = runs[pair];
        const auto& fine = runs[pair + 1];
        const auto coarse_hz = rates[pair];
        for (std::size_t j = 0; j <= common_rate; ++j) {
            const auto& a = coarse.aligned[j];
            const auto& b = fine.aligned[j];
            require(norm((a.observed - b.observed) - (a.discrete - b.discrete)) <= a.budget + b.budget,
                    fixture, coarse_hz, j * coarse_hz / common_rate + 1, "refinement traces differ at matched time");
        }
        require(coarse.measured_gap > 0 && fine.measured_gap > 0 &&
                coarse.predicted_gap > coarse.gap_allowance && fine.predicted_gap > fine.gap_allowance,
                fixture, coarse_hz, coarse_hz + 1, "refinement error must resolve above the allowance");
        const auto observed = log(coarse.measured_gap / fine.measured_gap) / log(Decimal(2));
        const auto lower = log((coarse.predicted_gap - coarse.gap_allowance) /
                              (fine.predicted_gap + fine.gap_allowance)) / log(Decimal(2));
        const auto upper = log((coarse.predicted_gap + coarse.gap_allowance) /
                              (fine.predicted_gap - fine.gap_allowance)) / log(Decimal(2));
        require(observed >= lower && observed <= upper,
                fixture, coarse_hz, coarse_hz + 1, "refinement order exceeds the predicted interval");
        std::cout << fixture.name << " " << coarse_hz << "->" << rates[pair + 1] << " Hz order=" << observed
                  << " expected_interval=[" << lower << ", " << upper << "]\n";
    }
}

void check_sign_perturbations()
{
    const auto hz = rates.front();
    const auto h = Decimal(1) / hz;
    const auto growth = gauss_multiplier(h);
    const auto fall = gauss_multiplier(-h);
    const auto lc = read_trace(oscillator, hz, 2, true);
    require(lc.front().values == std::array{1.0, 0.0, 0.0}, oscillator, hz, 1, "perturbed initialization");
    const State lc_next{lc[1].values[0], lc[1].values[1]};
    const auto energy_drift = lc_next.x * lc_next.x + lc_next.y * lc_next.y - 1;
    require(norm(lc_next - circle(rotation_angle(h))) > allowance(1) &&
            norm(lc_next - State{(growth + fall) / 2, (growth - fall) / 2}) <= allowance(1) &&
            energy_drift > 2 * allowance(1) + allowance(1) * allowance(1) + 16 * epsilon,
            oscillator, hz, 2, "reversed coupling must fail the LC oracle and match the growing modes");

    const auto rc = read_trace(decay, hz, 2, true);
    const auto [initial, source, slope] = rc.front().values;
    require(initial == 1 && source == 0 && initial * slope > 0, decay, hz, 1,
            "reversed coupling must preserve the initial state and reverse the initial power");
    const Decimal voltage = rc[1].values[0];
    const auto power = voltage * Decimal(rc[1].values[2]);
    require(abs(voltage - fall) > allowance(1) && abs(voltage - growth) <= allowance(1) &&
            rc[1].values[1] == 0 && power > 0,
            decay, hz, 2, "reversed coupling must fail the decay oracle and yield rising voltage and positive power");
    std::cout << "LC reversed sign first state failure at step 2: x=" << lc_next.x << " y=" << lc_next.y
              << " relative_energy_drift=" << energy_drift << '\n'
              << "RC reversed sign at step 1: power=" << initial * slope
              << ", first state failure at step 2: voltage=" << voltage << " power=" << power << '\n';
}

std::vector<Sample> saved_profile(const Fixture& fixture)
{
    const auto diagram = s7tests::read_json_object(std::filesystem::path(S7_EXAMPLES_DIR) / fixture.file);
    const auto rate = s7::Rate::from_seconds(diagram.at("dt").to_number<double>());
    const auto duration = diagram.at("studio_run").as_object().at("runtime_seconds").to_number<double>();
    const auto publications = rate.whole_samples(duration);
    require(rate == s7::Rate{saved_rate, 1} && publications == 10'000,
            fixture, saved_rate, 0, "expected the saved 10 second, 1 kHz profile");
    auto full = read_trace(fixture, saved_rate, static_cast<std::size_t>(*publications));
    const auto prefix = read_trace(fixture, saved_rate, saved_rate + 1);
    const auto same_bits = [](double a, double b) {
        return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
    };
    for (std::size_t n = 0; n < prefix.size(); ++n) {
        require(std::ranges::equal(full[n].values, prefix[n].values, same_bits) &&
                same_bits(full[n].residual, prefix[n].residual), fixture, saved_rate, n + 1,
                "saved run diverged from the one-second profile");
    }
    std::cout << fixture.name << " saved step=" << full.size() << " timestamp_ns="
              << rate.step_time_ns(full.size()) << " physical_ns=" << rate.step_time_ns(full.size() - 1)
              << " bitwise_prefix_samples=" << prefix.size() << '\n';
    return full;
}
} // namespace

int main(int argc, char** argv) try {
    s7::register_builtin_elements(s7::ElementRegistry::instance());
    std::cout << std::scientific << std::setprecision(12);
    if (argc == 2 && std::string_view(argv[1]) == "--saved") {
        check_oscillator(saved_rate, saved_profile(oscillator));
        check_decay(saved_rate, saved_profile(decay));
        return 0;
    }
    if (argc != 1) throw std::invalid_argument("expected no arguments or --saved");
    std::array<Comparison, rates.size()> oscillator_runs, decay_runs;
    for (std::size_t i = 0; i < rates.size(); ++i) {
        const auto hz = rates[i];
        oscillator_runs[i] = check_oscillator(hz, read_trace(oscillator, hz, hz + 1));
        decay_runs[i] = check_decay(hz, read_trace(decay, hz, hz + 1));
    }
    check_refinement(oscillator, oscillator_runs);
    check_refinement(decay, decay_runs);
    check_sign_perturbations();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
