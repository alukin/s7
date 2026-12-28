// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagram_harness.hpp"

#include <s7/schema_library.hpp>
#include <s7/json_parse.hpp>

#include <charconv>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string_view>

namespace {
namespace json = boost::json;
using Clock = std::chrono::steady_clock;

auto elapsed(Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}

std::uint64_t parse_count(std::string_view text)
{
    std::uint64_t result = 0;
    const auto end = text.data() + text.size();
    const auto [position, error] = std::from_chars(text.data(), end, result);
    if (error != std::errc{} || position != end)
        throw std::invalid_argument("Expected a nonnegative integer count");
    return result;
}

void emit(const json::object& line)
{
    std::cout << json::serialize(line) << '\n';
}

std::string hex(double value)
{
    std::ostringstream out;
    out << std::hexfloat << value;
    return out.str();
}

json::array read_values(const s7::ObservationSnapshot& snapshot,
                        const std::vector<s7::ProbePoint>& probes, const s7::Rate& rate)
{
    if (snapshot.model_time_ns != rate.step_time_ns(snapshot.step)
        || snapshot.samples.size() != probes.size())
        throw std::logic_error("Unexpected observation boundary");
    json::array values;
    for (std::size_t i = 0; i < probes.size(); ++i) {
        const auto& sample = snapshot.samples[i];
        if (sample.element_id != probes[i].element_id || sample.port != probes[i].port
            || sample.step != snapshot.step || sample.model_time_ns != snapshot.model_time_ns
            || sample.type != s7::SignalType::F64)
            throw std::logic_error("Unexpected observation port, type, or stamp");
        values.emplace_back(hex(sample.as_real()));
    }
    return values;
}

void benchmark(const s7::Schema& schema, const s7::Rate& rate, const std::vector<s7::ProbePoint>& probes,
               std::uint64_t publications, std::uint64_t warmups, std::uint64_t repetitions)
{
    if (repetitions == 0) throw std::invalid_argument("REPETITIONS must be positive");
    if (warmups > std::numeric_limits<std::uint64_t>::max() - repetitions)
        throw std::invalid_argument("Total benchmark repetitions overflow");
    json::array results;
    for (std::uint64_t run = 0; run < warmups + repetitions; ++run) {
        const auto compile_start = Clock::now();
        s7::NodeRuntime runtime(s7::Compiler::compile(schema));
        runtime.set_model_time_rate(rate);
        const auto compile_time = elapsed(compile_start);
        const auto start = Clock::now();
        for (std::uint64_t step = 0; step < publications; ++step) runtime.step();
        const auto stepping_time = elapsed(start);
        if (run < warmups) continue;
        s7::ObservationService observer(runtime);
        const auto snapshot = observer.snapshot(probes);
        if (snapshot.step != publications) throw std::logic_error("Unexpected final benchmark publication");
        const auto diagnostics = runtime.numerical_diagnostics();
        results.emplace_back(json::object{{"compile_ns", compile_time}, {"stepping_ns", stepping_time},
                                          {"endpoint", read_values(snapshot, probes, rate)},
                                          {"derivative_vectors", diagnostics.base_derivative_vectors +
                                                                 diagnostics.trial_derivative_vectors},
                                          {"newton_iterations", diagnostics.solver_iterations},
                                          {"jacobian_probes", diagnostics.jacobian_probes},
                                          {"stage_residual_evaluations", diagnostics.stage_residual_evaluations}});
    }
    emit({{"status", "benchmark_complete"}, {"publications", publications}, {"runs", std::move(results)}});
}
} // namespace

int main(int argc, char** argv)
{
    const bool help = argc == 2 && std::string_view(argv[1]) == "--help";
    const bool timing = argc == 7 && std::string_view(argv[4]) == "--benchmark";
    if (help || (argc != 4 && !timing)) {
        std::cerr << "usage: trace DIAGRAM PROBE_SIDECAR PUBLICATIONS [--benchmark WARMUPS REPETITIONS]\n";
        return help ? 0 : 2;
    }
    try {
        const auto publications = parse_count(argv[3]);
        if (publications == 0) throw std::invalid_argument("PUBLICATIONS must be positive");
        s7::register_builtin_elements(s7::ElementRegistry::instance());
        const auto start = Clock::now();
        std::ifstream input(argv[1], std::ios::binary);
        if (!input) throw std::runtime_error("Cannot open diagram");
        std::ostringstream text;
        text << input.rdbuf();
        auto diagram = s7::parse_json(text.str()).as_object();
        auto schema = s7::SchemaLibraryLoader::build_schema(s7::schema_document_payload(diagram));
        if (!schema.rate()) schema.set_rate(s7::Rate::from_seconds(diagram.at("dt").to_number<double>()));
        const auto validation = s7::Validator::validate(schema);
        if (!validation.ok()) {
            json::array errors;
            for (const auto& error : validation.errors) errors.emplace_back(error);
            emit({{"status", "validation_rejected"}, {"errors", std::move(errors)}});
            return 3;
        }
        auto graph = s7::Compiler::compile(schema);
        if (graph.domains.size() != 1) throw std::logic_error("Expected one local rate domain");
        const auto rate = graph.domains.front().rate;
        const auto probes = s7tests::probe_points(s7tests::load_probes(argv[2]));
        json::array regions, memory, trapezoid_rhs, ports;
        for (const auto& region : graph.coupled_regions) {
            json::array states, upstream;
            for (const auto& id : region.state_ids) states.emplace_back(id);
            for (const auto& id : region.upstream_state_ids) upstream.emplace_back(id);
            regions.emplace_back(json::object{{"method", static_cast<int>(region.method)},
                                              {"states", states}, {"upstream", upstream},
                                              {"step", hex(static_cast<double>(region.step_seconds))}});
        }
        for (const auto& id : graph.memory_order) memory.emplace_back(id);
        for (const auto& id : graph.trapezoid_rhs) trapezoid_rhs.emplace_back(id);
        for (const auto& probe : probes)
            ports.emplace_back(json::array{probe.element_id, probe.port});
        if (timing) {
            benchmark(schema, rate, probes, publications, parse_count(argv[5]), parse_count(argv[6]));
            return 0;
        }
        s7::NodeRuntime runtime(std::move(graph));
        runtime.set_model_time_rate(rate);
        s7::ObservationService observer(runtime);
        emit({{"status", "compiled"}, {"rate", json::array{rate.numerator, rate.denominator}},
              {"compile_ns", elapsed(start)}, {"memory_order", memory}, {"ports", ports},
              {"regions", regions}, {"trapezoid_rhs", trapezoid_rhs},
              {"resolved_schema", diagram.at("schema")}});
        std::int64_t step_ns = 0;
        std::int64_t observe_ns = 0;
        for (std::uint64_t j = 0; j < publications; ++j) {
            const auto begin = Clock::now();
            try {
                runtime.step();
            } catch (const std::exception& error) {
                const auto restored = observer.snapshot(probes);
                std::string retry;
                // Repeat only the reproduced fault fixture; keep the initial failure.
                if (diagram.at("id").as_string() == "trapezoid_fault") {
                    try { runtime.step(); }
                    catch (const std::exception& again) { retry = again.what(); }
                }
                const auto after_retry = observer.snapshot(probes);
                emit({{"status", "step_failed"}, {"attempted_step", j + 1},
                      {"completed_step", restored.step}, {"error", error.what()},
                      {"restored", read_values(restored, probes, rate)},
                      {"retry_error", retry}, {"after_retry_step", after_retry.step},
                      {"after_retry", read_values(after_retry, probes, rate)}});
                return 4;
            }
            step_ns += elapsed(begin);
            const auto observation = Clock::now();
            const auto snapshot = observer.snapshot(probes);
            if (snapshot.step != j + 1) throw std::logic_error("Unexpected completed step");
            auto values = read_values(snapshot, probes, rate);
            observe_ns += elapsed(observation);
            const auto sample_diagnostics = runtime.numerical_diagnostics();
            emit({{"n", j}, {"step", snapshot.step}, {"model_ns", *snapshot.model_time_ns},
                  {"values", std::move(values)},
                  {"gauss_residual", sample_diagnostics.max_last_normalized_residual},
                  {"gauss_newton_total", sample_diagnostics.solver_iterations}});
        }
        const auto diagnostics = runtime.numerical_diagnostics();
        emit({{"status", "complete"}, {"stepping_ns", step_ns}, {"observation_ns", observe_ns},
              {"derivative_vectors", diagnostics.base_derivative_vectors + diagnostics.trial_derivative_vectors},
              {"newton_iterations", diagnostics.solver_iterations},
              {"jacobian_probes", diagnostics.jacobian_probes},
              {"line_search_trials", diagnostics.line_search_trials}});
    } catch (const std::exception& error) {
        emit({{"status", "harness_error"}, {"error", error.what()}});
        return 5;
    }
}
