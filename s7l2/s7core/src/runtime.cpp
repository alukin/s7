// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#include "s7/core.hpp"
#include "s7/array_port.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <format>
#include <stdexcept>
#include <limits>
#include <unordered_map>

#include "s7/buffered_output.hpp"

namespace s7 {
namespace {
// Signal storage is 1, 2, 4, 8, 16 or 32 bytes. Fixed-size copies inline to a
// few moves instead of a libc call per output per step.
inline void copy_value(void* destination, const void* source, const std::size_t bytes) noexcept
{
    switch (bytes) {
    case 8: std::memcpy(destination, source, 8); return;
    case 16: std::memcpy(destination, source, 16); return;
    case 4: std::memcpy(destination, source, 4); return;
    case 32: std::memcpy(destination, source, 32); return;
    case 2: std::memcpy(destination, source, 2); return;
    case 1: std::memcpy(destination, source, 1); return;
    default: std::memcpy(destination, source, bytes);
    }
}
constexpr std::size_t next_slot(const std::size_t slot) { return slot == 2 ? 0 : slot + 1; }
constexpr std::size_t previous_slot(const std::size_t slot) { return slot == 0 ? 2 : slot - 1; }
} // namespace

void NodeRuntime::TrialRegion::add_output(void* value_ptr, std::size_t bytes) {
    if (bytes > 32) throw std::invalid_argument("Numerical trial output exceeds snapshot storage.");
    outputs.push_back({.value_ptr=value_ptr, .bytes=bytes});
}

void NodeRuntime::TrialRegion::capture() {
    for (auto& output : outputs) copy_value(output.base.data(), output.value_ptr, output.bytes);
}

void NodeRuntime::TrialRegion::restore() noexcept {
    for (auto& output : outputs) copy_value(output.value_ptr, output.base.data(), output.bytes);
}

void NodeRuntime::TrialRegion::replay(std::size_t* evaluated) {
    for (auto* element : rhs_execution) {
        element->step();
        if (evaluated) ++*evaluated;
    }
}

void NodeRuntime::CoupledStage::prepare_storage() {
    const auto n = region.states.size(), d = 2*n;
    base.resize(n); f0.resize(n); current.resize(n); endpoint.resize(n);
    stage1.resize(n); stage2.resize(n); f1.resize(n); f2.resize(n); probe_magnitude.resize(n);
    k.resize(d); residual.resize(d); displaced.resize(d); candidate.resize(d);
    candidate_residual.resize(d); jacobian.resize(d*d); rhs.resize(d);
    delta.resize(d); row_scale.resize(d);
    diagnostics.scratch_payload_bytes = sizeof(double)*(9*n + 8*d + d*d) +
        trial.outputs.size()*sizeof(TrialRegion::Output) + stage_inputs.size()*sizeof(StageInput);
}

void NodeRuntime::flush_outputs()
{
    std::exception_ptr failure;
    for (const auto& [id, element] : graph_.elements) {
        if (auto* output = dynamic_cast<BufferedOutput*>(element.get())) {
            try { output->flush(); }
            catch (...) { if (!failure) failure = std::current_exception(); }
        }
    }
    if (failure) std::rethrow_exception(failure);
}

NodeRuntime::NodeRuntime(ExecutableGraph executable_graph) : graph_(std::move(executable_graph))
{
    for (const auto& [id, element] : graph_.elements) {
        if (element->has_array_ports() && !graph_.array_ports_validated_) {
            throw std::invalid_argument("Element '" + id + "' registers array ports. Array execution is not available.");
        }
    }
    if (graph_.domains.empty()) {
        // A graph built without rate domains (not by Compiler) is one domain.
        DomainState state;
        state.causal = graph_.causal_execution;
        state.memory = graph_.memory_execution;
        state.trapezoid_rhs = graph_.trapezoid_rhs_execution;
        domains_.push_back(std::move(state));
    } else {
        for (const auto& domain : graph_.domains) {
            DomainState state;
            state.rate = domain.rate;
            state.causal = domain.causal_execution;
            state.memory = domain.memory_execution;
            state.trapezoid_rhs = domain.trapezoid_rhs_execution;
            state.captures = domain.captures;
            domains_.push_back(std::move(state));
        }
    }
    for (std::size_t a = 0; a < domains_.size(); ++a)
        for (std::size_t b = a + 1; b < domains_.size(); ++b)
            if (domains_[a].rate == domains_[b].rate) interleaved_ = true;
    for (auto& region : graph_.coupled_regions) {
        auto domain = std::ranges::find_if(domains_, [&](const DomainState& state) {
            return state.rate == region.rate;
        });
        // A rate divided by a round trip (ADR-033): the region's own domain.
        if (!region.state_ids.empty() && graph_.domains.size() == domains_.size()) {
            if (const auto it = graph_.domain_of.find(region.state_ids.front()); it != graph_.domain_of.end())
                domain = domains_.begin() + static_cast<std::ptrdiff_t>(it->second);
        }
        if (domain == domains_.end()) throw std::logic_error("Compiled coupled region has no rate domain.");
        CoupledStage stage;
        stage.region = std::move(region);
        domain->coupled_stages.push_back(std::move(stage));
    }
    for (auto& domain : domains_) build_domain(domain);
}

NodeRuntime::~NodeRuntime() = default;

void NodeRuntime::build_domain(DomainState& domain)
{
    const auto add_array_output = [&domain](Element& element, const Port& port, bool memory) {
        auto* slot = dynamic_cast<ArrayElement&>(element).array_outputs_.at(port.index).get();
        if (!slot) throw std::logic_error("Compiled array output has no slot.");
        if (memory) {
            if (!slot->published_) throw std::invalid_argument("Causal array memory output requires an initial value.");
            slot->mode_ = ArrayOutputSlot::Mode::MemoryIdle;
            domain.array_memory_outputs.push_back(slot);
        } else {
            slot->mode_ = ArrayOutputSlot::Mode::Direct;
        }
        domain.array_outputs.push_back(slot);
    };
    // Memory-phase order does not change results: each element's published
    // value is restored right after it steps. Elements whose step() advances
    // private state beyond their outputs step last, so a fault in another
    // memory element cannot leave that state advanced for the retry (ADR-029).
    std::ranges::stable_partition(domain.memory, [](const Element* element) { return element->memory_state_is_published(); });
    domain.memory_output_ranges.reserve(domain.memory.size());
    for (auto* element : domain.memory) {
        const auto ports = element->output_ports();
        const auto begin = domain.memory_outputs.size();
        domain.memory_outputs.reserve(begin + ports.size());
        for (const auto& port : ports) {
            if (port.array_descriptor) {
                add_array_output(*element, port, true);
                continue;
            }
            domain.memory_outputs.push_back(MemoryOutput{
                .value_ptr = port.value_ptr,
                .bytes = signal_type_info(port.type).storage_bytes,
            });
        }
        domain.memory_output_ranges.push_back(MemoryOutputRange{begin, domain.memory_outputs.size()});
        auto* integration = dynamic_cast<TrapezoidIntegration*>(element);
        const bool implicit = integration && integration->implicit_trapezoid_enabled();
        domain.implicit_memory.push_back(implicit);
        if (implicit) {
            domain.trapezoids.push_back({integration, domain.memory_output_ranges.back()});
            for (const auto& port : ports) {
                domain.trapezoid_trial.add_output(port.value_ptr, signal_type_info(port.type).storage_bytes);
            }
        }
    }

    for (auto* element : domain.causal) {
        for (const auto& port : element->output_ports()) {
            if (port.array_descriptor) {
                add_array_output(*element, port, false);
                continue;
            }
            const auto bytes = signal_type_info(port.type).storage_bytes;
            if (bytes == 8) {
                domain.causal_outputs8.push_back(port.value_ptr);
                continue;
            }
            domain.causal_outputs.push_back(CausalOutput{.value_ptr = port.value_ptr, .bytes = bytes});
        }
    }
    domain.causal_snapshot8.resize(domain.causal_outputs8.size());
    for (auto* element : domain.trapezoid_rhs) {
        for (const auto& port : element->output_ports()) {
            domain.trapezoid_trial.add_output(port.value_ptr, signal_type_info(port.type).storage_bytes);
        }
    }
    domain.trapezoid_trial.rhs_execution = domain.trapezoid_rhs;
    for (auto& stage : domain.coupled_stages) {
        stage.trial.rhs_execution = stage.region.rhs_execution;
        for (auto* value : stage.region.states) {
            const auto it = std::ranges::find_if(domain.memory_outputs, [value](const MemoryOutput& output) {
                return output.value_ptr == value;
            });
            if (it == domain.memory_outputs.end()) throw std::logic_error("Compiled numerical state has no memory output in its rate domain.");
            stage.memory_output_indices.push_back(static_cast<std::size_t>(it-domain.memory_outputs.begin()));
            stage.trial.add_output(value, sizeof(double));
            const auto memory_index = std::ranges::find_if(domain.memory_output_ranges, [index=stage.memory_output_indices.back()]
                (const MemoryOutputRange& range) { return range.begin <= index && index < range.end; });
            domain.implicit_memory[static_cast<std::size_t>(memory_index-domain.memory_output_ranges.begin())] = true;
        }
        for (auto* element : stage.region.rhs_execution)
            for (const auto& port : element->output_ports())
                stage.trial.add_output(port.value_ptr, signal_type_info(port.type).storage_bytes);
    }
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> stage_of;
    for (std::size_t index = 0; index < domain.coupled_stages.size(); ++index) {
        const auto& stage = domain.coupled_stages[index];
        for (std::size_t state = 0; state < stage.region.state_ids.size(); ++state)
            stage_of.emplace(stage.region.state_ids[state], std::pair{index, state});
    }
    for (std::size_t index = 0; index < domain.coupled_stages.size(); ++index) {
        auto& stage = domain.coupled_stages[index];
        for (const auto& id : stage.region.upstream_state_ids) {
            const auto [source, state] = stage_of.at(id);
            if (source >= index) throw std::logic_error("Coupled stage dependency is not topologically ordered.");
            auto* value = domain.coupled_stages[source].region.states[state];
            stage.stage_inputs.push_back({.value=value, .source_stage=source, .source_state=state});
            stage.trial.add_output(value, sizeof(double));
        }
        stage.prepare_storage();
    }
}

void NodeRuntime::stage_trapezoids(DomainState& domain) {
    if (domain.trapezoids.empty()) return;
    domain.trapezoid_trial.capture();
    try {
        for (auto& stage : domain.trapezoids) stage.integration->prepare_trapezoid_step();
        for (auto& stage : domain.trapezoids) stage.integration->publish_trapezoid_candidate();
        constexpr int max_iterations = 64;
        for (int iteration = 0; iteration < max_iterations; ++iteration) {
            domain.trapezoid_trial.replay();
            bool converged = true;
            for (auto& stage : domain.trapezoids) {
                converged = stage.integration->prepare_trapezoid_correction() && converged;
            }
            if (!converged && iteration + 1 == max_iterations) break;
            for (auto& stage : domain.trapezoids) stage.integration->publish_trapezoid_candidate();
            if (converged) {
                for (const auto& stage : domain.trapezoids) {
                    for (auto i = stage.outputs.begin; i < stage.outputs.end; ++i) {
                        auto& output = domain.memory_outputs[i];
                        copy_value(output.staged[next_slot(domain.staged_index)].data(), output.value_ptr, output.bytes);
                    }
                }
                domain.trapezoid_trial.restore();
                return;
            }
        }
        std::optional<double> max_residual;
        const Element* worst_element = nullptr;
        for (const auto& stage : domain.trapezoids) {
            const auto* element = dynamic_cast<const Element*>(stage.integration);
            if (!element || element->output_ports().empty()) continue;
            const auto residual = visit_signal_type(element->output_ports().front().type,
                [element]<SignalType Type>() -> std::optional<double> {
                    if constexpr (signal_type_info(Type).is_floating()) {
                        if (const auto* integrator = dynamic_cast<const TrapezoidIntegratorT<Type>*>(element))
                            return integrator->trapezoid_relative_residual();
                    }
                    return std::nullopt;
                });
            if (residual && (!max_residual || *residual > *max_residual)) {
                max_residual = residual;
                worst_element = element;
            }
        }
        const auto found = std::ranges::find_if(graph_.elements, [worst_element](const auto& entry) {
            return entry.second.get() == worst_element;
        });
        const std::string state = found == graph_.elements.end() ? "" : " at '" + found->first + "'";
        const auto detail = max_residual ? std::format(" Largest relative residual: {:.6g}{}.", *max_residual, state) : "";
        throw std::runtime_error(std::format(
            "Implicit TrapezoidIntegrator did not converge after {} fixed-point iterations.{} "
            "Reduce dt (fixed-point solver requires a contractive step).", max_iterations, detail));
    } catch (...) {
        domain.trapezoid_trial.restore();
        throw;
    }
}

namespace {
void require_finite(const std::vector<double>& values, const char* context) {
    for (const double value : values)
        if (!std::isfinite(value)) throw std::runtime_error(std::string("Nonfinite ") + context + " in coupled integration.");
}
}

void NodeRuntime::evaluate_derivative(CoupledStage& stage, const std::vector<double>& state,
                                      std::vector<double>& result) {
    require_finite(state, "trial state");
    for (std::size_t i = 0; i < state.size(); ++i) *stage.region.states[i] = state[i];
    stage.trial.replay(&stage.diagnostics.pure_element_evaluations);
    for (std::size_t i = 0; i < result.size(); ++i) result[i] = *stage.region.derivatives[i];
    require_finite(result, "trial derivative");
    ++stage.diagnostics.trial_derivative_vectors;
}

void NodeRuntime::stage_residual(CoupledStage& stage, const std::vector<double>& k,
                                 std::vector<double>& result) {
    constexpr double a11 = .25, a12 = .25-0.28867513459481288225;
    constexpr double a21 = .25+0.28867513459481288225, a22 = .25;
    const auto n = stage.region.states.size();
    const auto h = stage.region.step_seconds;
    for (std::size_t i = 0; i < n; ++i) {
        stage.stage1[i] = stage.base[i] + h*(a11*k[i]+a12*k[n+i]);
        stage.stage2[i] = stage.base[i] + h*(a21*k[i]+a22*k[n+i]);
    }
    for (const auto& input : stage.stage_inputs) *input.value = input.first;
    evaluate_derivative(stage, stage.stage1, stage.f1);
    for (const auto& input : stage.stage_inputs) *input.value = input.second;
    evaluate_derivative(stage, stage.stage2, stage.f2);
    for (std::size_t i = 0; i < n; ++i) {
        result[i] = k[i]-stage.f1[i];
        result[n+i] = k[n+i]-stage.f2[i];
    }
    require_finite(result, "stage residual");
    ++stage.diagnostics.stage_residual_evaluations;
}

void NodeRuntime::solve_gauss_legendre(CoupledStage& stage) {
    const auto n = stage.region.states.size(), d = 2*n;
    for (std::size_t i = 0; i < n; ++i) stage.k[i] = stage.k[n+i] = stage.f0[i];
    stage_residual(stage, stage.k, stage.residual);
    constexpr double atol = 1e-13, rtol = 1e-13;
    const auto normalized_residual = [&](const std::vector<double>& residual) {
        double maximum = 0;
        for (std::size_t i = 0; i < d; ++i) {
            const auto state = i < n ? i : i-n;
            const double magnitude = std::max({std::abs(stage.base[state]),
                                               std::abs(stage.stage1[state]),
                                               std::abs(stage.stage2[state])});
            // The residual has derivative units. Convert the state tolerance
            // to derivative units and retain a floor for state rounding.
            const double tolerance = (atol + rtol*magnitude +
                16*std::numeric_limits<double>::epsilon()*magnitude)/stage.region.step_seconds;
            maximum = std::max(maximum, std::abs(residual[i])/tolerance);
        }
        return maximum;
    };
    constexpr int max_iterations = 12;
    for (int iteration = 0;; ++iteration) {
        const double normalized = normalized_residual(stage.residual);
        if (!std::isfinite(normalized)) throw std::runtime_error("Nonfinite Gauss-Legendre normalized residual.");
        stage.diagnostics.max_last_normalized_residual = normalized;
        if (normalized <= 1) {
            for (std::size_t i = 0; i < n; ++i)
                stage.current[i] = stage.base[i] + stage.region.step_seconds*(stage.k[i]+stage.k[n+i])/2;
            require_finite(stage.current, "Gauss-Legendre endpoint");
            return;
        }
        if (iteration == max_iterations)
            throw std::runtime_error("Gauss-Legendre stage solve did not converge after 12 Newton iterations; residual=" +
                                     std::to_string(normalized) + ".");
        // Probe step sizes come from the current iterate's stages: each probe
        // below overwrites stage1/stage2 with its displaced stages.
        for (std::size_t state = 0; state < n; ++state)
            stage.probe_magnitude[state] = std::max({std::abs(stage.base[state]),
                std::abs(stage.stage1[state]), std::abs(stage.stage2[state])});
        for (std::size_t col = 0; col < d; ++col) {
            stage.candidate = stage.k;
            const auto state = col < n ? col : col-n;
            const double stage_magnitude = stage.probe_magnitude[state];
            const double epsilon = std::sqrt(std::numeric_limits<double>::epsilon())*
                std::max({1., std::abs(stage.k[col]), stage_magnitude/stage.region.step_seconds});
            stage.candidate[col] += epsilon;
            stage_residual(stage, stage.candidate, stage.displaced);
            ++stage.diagnostics.jacobian_probes;
            for (std::size_t row = 0; row < d; ++row)
                stage.jacobian[row*d+col] = (stage.displaced[row]-stage.residual[row])/epsilon;
        }
        require_finite(stage.jacobian, "Gauss-Legendre Jacobian");
        for (std::size_t row = 0; row < d; ++row) {
            stage.rhs[row] = -stage.residual[row];
            double scale = 0;
            for (std::size_t col = 0; col < d; ++col)
                scale = std::max(scale, std::abs(stage.jacobian[row*d+col]));
            stage.row_scale[row] = scale;
            if (!(scale > 0)) throw std::runtime_error("Singular Gauss-Legendre stage Jacobian.");
        }
        // Scaled partial pivoting: the threshold is relative to the row,
        // rather than a fixed absolute number tied to one state scale.
        for (std::size_t col = 0; col < d; ++col) {
            std::size_t pivot = col;
            for (std::size_t row = col+1; row < d; ++row)
                if (std::abs(stage.jacobian[row*d+col])/stage.row_scale[row] >
                    std::abs(stage.jacobian[pivot*d+col])/stage.row_scale[pivot]) pivot = row;
            if (std::abs(stage.jacobian[pivot*d+col]) <=
                64*std::numeric_limits<double>::epsilon()*stage.row_scale[pivot])
                throw std::runtime_error("Ill-conditioned Gauss-Legendre stage Jacobian.");
            if (pivot != col) {
                for (std::size_t j = 0; j < d; ++j)
                    std::swap(stage.jacobian[col*d+j], stage.jacobian[pivot*d+j]);
                std::swap(stage.rhs[col], stage.rhs[pivot]);
                std::swap(stage.row_scale[col], stage.row_scale[pivot]);
            }
            for (std::size_t row = col+1; row < d; ++row) {
                const double factor = stage.jacobian[row*d+col]/stage.jacobian[col*d+col];
                for (std::size_t j = col; j < d; ++j)
                    stage.jacobian[row*d+j] -= factor*stage.jacobian[col*d+j];
                stage.rhs[row] -= factor*stage.rhs[col];
            }
        }
        for (std::size_t reverse = d; reverse > 0; --reverse) {
            const auto row = reverse-1;
            double value = stage.rhs[row];
            for (std::size_t col = row+1; col < d; ++col) value -= stage.jacobian[row*d+col]*stage.delta[col];
            stage.delta[row] = value/stage.jacobian[row*d+row];
        }
        require_finite(stage.delta, "Gauss-Legendre Newton correction");
        bool reduced = false;
        for (int search = 0; search < 10; ++search) {
            const double factor = std::ldexp(1., -search);
            for (std::size_t i = 0; i < d; ++i) stage.candidate[i] = stage.k[i]+factor*stage.delta[i];
            stage_residual(stage, stage.candidate, stage.candidate_residual);
            ++stage.diagnostics.line_search_trials;
            if (normalized_residual(stage.candidate_residual) < normalized) {
                stage.k.swap(stage.candidate);
                stage.residual.swap(stage.candidate_residual);
                reduced = true;
                break;
            }
        }
        ++stage.diagnostics.solver_iterations;
        if (!reduced) throw std::runtime_error("Gauss-Legendre line search did not reduce the stage residual.");
    }
}

void NodeRuntime::stage_coupled(DomainState& domain) {
    const auto next = next_slot(domain.staged_index);
    for (auto& stage : domain.coupled_stages) {
        for (auto& input : stage.stage_inputs) {
            const auto& source = domain.coupled_stages[input.source_stage];
            input.first = source.stage1[input.source_state];
            input.second = source.stage2[input.source_state];
        }
        stage.trial.capture();
        try {
            const auto n = stage.region.states.size();
            for (std::size_t i = 0; i < n; ++i) {
                stage.base[i] = *stage.region.states[i];
                stage.f0[i] = *stage.region.derivatives[i];
            }
            require_finite(stage.base, "published state");
            require_finite(stage.f0, "base derivative");
            ++stage.diagnostics.base_derivative_vectors;
            if (stage.region.method == CoupledMethod::EulerSubsteps) {
                stage.current = stage.base;
                const double delta = stage.region.step_seconds/stage.region.substeps;
                for (int j = 0; j < stage.region.substeps; ++j) {
                    if (j > 0) evaluate_derivative(stage, stage.current, stage.f1);
                    const auto& f = j == 0 ? stage.f0 : stage.f1;
                    for (std::size_t i = 0; i < n; ++i) stage.endpoint[i] = stage.current[i]+delta*f[i];
                    require_finite(stage.endpoint, "Euler substep endpoint");
                    stage.current.swap(stage.endpoint);
                }
            } else {
                solve_gauss_legendre(stage);
            }
            stage.trial.restore();
            for (std::size_t i = 0; i < n; ++i) {
                auto& output = domain.memory_outputs[stage.memory_output_indices[i]];
                std::memcpy(output.staged[next].data(), &stage.current[i], sizeof(double));
            }
        } catch (...) {
            stage.trial.restore();
            ++stage.diagnostics.failed_steps;
            throw;
        }
    }
}

void NodeRuntime::roll_back_step(DomainState& domain) noexcept {
    for (auto* element : domain.causal) element->on_step_failure();
    for (auto* element : domain.memory) element->on_step_failure();
    // A direct evaluation, numerical trial or causal-memory step faulted:
    // restore every causal output, and the memory outputs published at the
    // start of this step, so the step is all-or-nothing instead of a mix of
    // this step's and the previous step's outputs (ADR-021). Before this
    // step's publication each memory output held the previous step's
    // published value, still intact in the previous slot. The step staged
    // only into the next slot, so the values to publish survive in the
    // current slot and a later successful step() republishes them. This
    // covers only published outputs, not private element state (e.g. a
    // filter's internal delay line) already advanced before the fault.
    {
        void* const* const outputs = domain.causal_outputs8.data();
        const std::uint64_t* const saved = domain.causal_snapshot8.data();
        const auto count = domain.causal_outputs8.size();
        for (std::size_t index = 0; index < count; ++index) std::memcpy(outputs[index], &saved[index], 8);
    }
    for (auto& output : domain.causal_outputs) {
        copy_value(output.value_ptr, output.snapshot.data(), output.bytes);
    }
    const auto previous = previous_slot(domain.staged_index);
    for (auto& output : domain.memory_outputs) {
        copy_value(output.value_ptr, output.staged[previous].data(), output.bytes);
    }
    for (auto* slot : domain.array_outputs) slot->abort_evaluation();
}

void NodeRuntime::set_model_time_step_ns(const std::optional<std::int64_t> step_ns) {
    if (step_ns && *step_ns <= 0) {
        throw std::invalid_argument("Model time step must be positive.");
    }
    set_model_time_rate(step_ns ? std::optional{Rate::reduced(1'000'000'000, static_cast<std::uint64_t>(*step_ns))}
                                : std::nullopt);
}

void NodeRuntime::set_model_time_rate(std::optional<Rate> rate) {
    if (rate) {
        *rate = Rate::reduced(rate->numerator, rate->denominator);
        for (const auto& [id, element] : graph_.elements) {
            // Declared rates in other domains are checked below, with their domain.
            if (graph_.domains.size() > 1 && graph_.rates.contains(id)) continue;
            if (const auto declared = element->declared_rate(); declared && *declared != *rate)
                throw std::invalid_argument("Model-time rate " + rate->to_string() + " conflicts with element '"
                    + id + "' at " + declared->to_string() + ". Change the run dt to match, or add a "
                    "Resampler where the rates meet.");
        }
        // Seeded and inferred rates count as much as declared ones: an element
        // validated at one rate must not be stepped as another, unless its rate
        // domain is joined through Resamplers to a domain at the model rate.
        std::vector<bool> joined(graph_.domains.size(), false);
        for (std::size_t i = 0; i < graph_.domains.size(); ++i) joined[i] = graph_.domains[i].rate == *rate;
        for (bool changed = true; changed;) {
            changed = false;
            for (const auto& [a, b] : graph_.domain_links) {
                if (joined[a] != joined[b]) { joined[a] = joined[b] = true; changed = true; }
            }
        }
        for (const auto& [id, resolved] : graph_.rates) {
            const auto domain = std::ranges::find_if(graph_.domains, [&](const RateDomain& d) { return d.rate == resolved; });
            if (resolved != *rate && (domain == graph_.domains.end() || !joined[static_cast<std::size_t>(domain - graph_.domains.begin())]))
                throw std::invalid_argument("Model-time rate " + rate->to_string() + " conflicts with element '"
                    + id + "', which runs at " + resolved.to_string() + ". Change the run dt to match, or add a "
                    "Resampler where the rates meet.");
        }
    }
    model_time_rate_ = rate;
    for (auto& domain : domains_) {
        if (rate) domain.sample_counter.emplace(domain.rate, *rate);
        else domain.sample_counter.reset();
    }
}

std::optional<Rate> NodeRuntime::graph_rate() const {
    std::optional<Rate> common;
    for (const auto& [id, rate] : graph_.rates) {
        if (common && *common != rate) return std::nullopt;
        common = rate;
    }
    return common;
}

namespace {
std::int64_t timestamp_ns(std::size_t step, Rate rate) {
    return rate.step_time_ns(step);
}
}
std::optional<std::int64_t> NodeRuntime::model_time_ns() const {
    if (!model_time_rate_) return std::nullopt;
    return timestamp_ns(step_count_, *model_time_rate_);
}
std::optional<double> NodeRuntime::model_time_seconds() const {
    if (!model_time_rate_) return std::nullopt;
    return static_cast<double>(static_cast<long double>(step_count_) * model_time_rate_->denominator
                               / model_time_rate_->numerator);
}

std::thread::id NodeRuntime::stepping_thread() const {
    return stepping_thread_.load();
}

void NodeRuntime::step() {
    if (domains_.size() == 1 && domains_.front().round_trip) {
        step_block(1);
        return;
    }
    if (step_count_ == std::numeric_limits<std::size_t>::max())
        throw std::overflow_error("Runtime step count exhausted.");
    if (model_time_rate_) static_cast<void>(timestamp_ns(step_count_ + 1, *model_time_rate_));
    stepping_thread_.store(std::this_thread::get_id());
    if (domains_.size() == 1) {
        step_domain(domains_.front());
    } else {
        if (delivery_fault_) std::rethrow_exception(delivery_fault_);
        // Several rate domains are scheduled only against a model time
        // (doc/S7_Sample_Rate_Model.md section 8.3); validation already
        // refuses domains that no Resampler joins.
        if (!model_time_rate_) {
            throw std::logic_error("This graph has several rate domains; set the model-time rate (the run's dt) "
                                   "to schedule them.");
        }
        // Each domain takes every sample at or before this step's model time,
        // input domains first. On a retry, each domain resumes from its
        // own committed sample count.
        const auto take = [this](DomainState& domain) {
            step_domain(domain);
            try {
                for (auto* resampler : domain.captures) resampler->capture_input();
            } catch (...) {
                // The sample is already committed and capture may have
                // partially delivered it. Replaying or skipping it
                // cannot guarantee a consistent receiver state.
                delivery_fault_ = std::current_exception();
                throw;
            }
        };
        if (!interleaved_) {
            for (auto& domain : domains_) {
                const auto target = domain.sample_counter->samples_through(step_count_);
                while (domain.steps < target) take(domain);
            }
        } else {
            // A rate divided by a round trip (ADR-033) has domains joined by
            // direct connections, which hold only the latest sample: take
            // samples in time order, and at equal times in domain order.
            for (auto& domain : domains_) domain.target = domain.sample_counter->samples_through(step_count_);
            for (;;) {
                DomainState* next = nullptr;
                for (auto& domain : domains_) {
                    if (domain.steps >= domain.target) continue;
                    if (!next || resampling::sample_before(domain.steps, domain.rate, next->steps, next->rate)) next = &domain;
                }
                if (!next) break;
                take(*next);
            }
        }
    }
    ++step_count_;
}

void NodeRuntime::step_domain(DomainState& domain) {
    if (!domain.staging_initialized) {
        // The first step publishes each output's initial value: every slot
        // starts with it, so publication and rollback change nothing.
        for (auto& output : domain.memory_outputs) {
            for (auto& slot : output.staged) copy_value(slot.data(), output.value_ptr, output.bytes);
        }
        domain.staged_index = 0;
        domain.staging_initialized = true;
    }
    const auto current = domain.staged_index;
    for (auto& output : domain.memory_outputs) {
        copy_value(output.value_ptr, output.staged[current].data(), output.bytes);
    }
    for (auto* slot : domain.array_memory_outputs) slot->mode_ = ArrayOutputSlot::Mode::MemoryEvaluating;

    // 8-byte outputs: one unaligned-safe 8-byte load and store each. Locals,
    // so stores through output pointers do not force reloading the vectors.
    {
        void* const* const outputs = domain.causal_outputs8.data();
        std::uint64_t* const saved = domain.causal_snapshot8.data();
        const auto count = domain.causal_outputs8.size();
        for (std::size_t index = 0; index < count; ++index) std::memcpy(&saved[index], outputs[index], 8);
    }
    for (auto& output : domain.causal_outputs) {
        copy_value(output.snapshot.data(), output.value_ptr, output.bytes);
    }
    std::size_t stepped = 0; // direct elements that ran or started this step
    try {
        for (auto* element : domain.causal) {
            ++stepped;
            element->step();
        }
        stage_coupled(domain);
        stage_trapezoids(domain);
    } catch (...) {
        roll_back_step(domain);
        record_fault(domain, stepped);
        notify_repeats(domain, stepped);
        throw;
    }

    // Each causal-memory element computes its next output from this step's
    // inputs into its storage; that value is staged into the next slot and
    // the published value restored from the current slot right away, so that
    // other causal-memory elements still read this step's values.
    const auto next = next_slot(current);
    for (std::size_t element_index = 0; element_index < domain.memory.size(); ++element_index) {
        if (domain.implicit_memory[element_index]) continue;
        try {
            domain.memory[element_index]->step();
        } catch (...) {
            roll_back_step(domain);
            // The faulting element may have advanced too (conservative).
            record_fault(domain, domain.causal.size(), element_index + 1);
            notify_repeats(domain, domain.causal.size(), element_index + 1);
            throw;
        }
        const auto range = domain.memory_output_ranges[element_index];
        for (std::size_t output_index = range.begin; output_index < range.end; ++output_index) {
            auto& output = domain.memory_outputs[output_index];
            copy_value(output.staged[next].data(), output.value_ptr, output.bytes);
            copy_value(output.value_ptr, output.staged[current].data(), output.bytes);
        }
    }
    // All resource acquisition and evaluation succeeded. Publish the array
    // handles and the next scalar memory staging at this domain boundary.
    for (auto* slot : domain.array_outputs) slot->commit(domain.steps + 1);
    domain.staged_index = next;
    ++domain.steps;
}

void NodeRuntime::notify_repeats(const DomainState& domain, const std::size_t stepped, const std::size_t memory_stepped) noexcept {
    for (std::size_t index = 0; index < stepped && index < domain.causal.size(); ++index) domain.causal[index]->on_step_repeats();
    for (std::size_t index = 0; index < memory_stepped && index < domain.memory.size(); ++index) {
        if (!domain.implicit_memory[index]) domain.memory[index]->on_step_repeats();
    }
}

void NodeRuntime::record_fault(const DomainState& domain, const std::size_t stepped, const std::size_t memory_stepped) {
    std::vector<std::string> advanced;
    const auto add = [&](const Element* element) {
        // Faults are rare: resolve the id by searching the graph's elements.
        for (const auto& [id, owned] : graph_.elements) {
            if (owned.get() == element) { advanced.push_back(id); break; }
        }
    };
    for (std::size_t index = 0; index < stepped && index < domain.causal.size(); ++index) {
        if (domain.causal[index]->has_state()) add(domain.causal[index]);
    }
    for (std::size_t index = 0; index < memory_stepped && index < domain.memory.size(); ++index) {
        if (!domain.implicit_memory[index] && !domain.memory[index]->memory_state_is_published()) add(domain.memory[index]);
    }
    if (advanced.empty()) return;
    ++retry_exactness_.inexact_faults;
    retry_exactness_.last_elements = std::move(advanced);
}

const std::string& NodeRuntime::runtime_instance_uuid() const {
    return graph_.runtime_instance_uuid;
}

const std::string& NodeRuntime::schema_instance_uuid() const {
    return graph_.schema_instance_uuid;
}

const std::string& NodeRuntime::element_instance_uuid_of(const std::string& element_id) const {
    const auto it = graph_.id_to_instance_uuid.find(element_id);
    if (it == graph_.id_to_instance_uuid.end()) {
        throw std::out_of_range("Unknown element id requested: '" + element_id + "'.");
    }
    return it->second;
}

const std::string& NodeRuntime::element_id_of_instance_uuid(const std::string& element_instance_uuid) const {
    const auto it = graph_.instance_uuid_to_id.find(element_instance_uuid);
    if (it == graph_.instance_uuid_to_id.end()) {
        throw std::out_of_range("Unknown element instance UUID requested: '" + element_instance_uuid + "'.");
    }
    return it->second;
}

const std::pair<std::string, std::size_t>& NodeRuntime::aliased_output(const std::string& element_id, const std::size_t port) const {
    const auto alias = graph_.output_aliases.find(element_id);
    if (alias == graph_.output_aliases.end()) {
        throw std::out_of_range("Unknown element output requested: '" + element_id + "'.");
    }
    if (port >= alias->second.size()) {
        throw std::out_of_range("Output port out of range for element '" + element_id + "'.");
    }
    return alias->second[port];
}

const Port& NodeRuntime::output_port(const std::string& element_id, std::size_t port) const {
    const auto element_it = graph_.elements.find(element_id);
    if (element_it == graph_.elements.end()) {
        const auto& [source, source_port] = aliased_output(element_id, port);
        return output_port(source, source_port);
    }

    // The port's storage address directly: Element::outputs() would build a
    // vector on every observation read.
    const auto ports = element_it->second->output_ports();
    if (port >= ports.size()) {
        throw std::out_of_range("Output port out of range for element '" + element_id + "'.");
    }

    return ports[port];
}

OutputBinding NodeRuntime::output_binding_of(const std::string& element_id, std::size_t port) const {
    const auto& output = output_port(element_id, port);
    if (output.array_descriptor) throw std::invalid_argument("Array output is unavailable through scalar observation.");
    return output.value_ptr;
}

std::pair<const ArrayOutputSlot&, Rate> NodeRuntime::array_observation_source(
    const std::string& element_id, const std::size_t port) const
{
    const auto thread = stepping_thread();
    if (thread != std::thread::id{} && thread != std::this_thread::get_id()) {
        throw std::logic_error("Array observation requires the runtime stepping thread.");
    }
    const auto found = graph_.elements.find(element_id);
    if (found == graph_.elements.end()) {
        const auto& [source, source_port] = aliased_output(element_id, port);
        return array_observation_source(source, source_port);
    }
    const auto* element = found->second.get();
    if (port >= element->output_count()) throw std::out_of_range("Array output port out of range.");
    const auto* array = dynamic_cast<const ArrayElement*>(element);
    if (!array || !element->output_ports()[port].array_descriptor) {
        throw std::invalid_argument("Output is not an array port.");
    }
    return {array->array_output(port), graph_.rates.at(element_id)};
}

const ArrayDescriptor* NodeRuntime::array_output_descriptor(const std::string& element_id, std::size_t port) const
{
    return output_port(element_id, port).array_descriptor;
}

std::expected<void, ArrayPoolError> NodeRuntime::admit_array_output(
    const std::string& element_id, std::size_t port, ArrayPool::Retention& admission,
    std::size_t max_slots, std::size_t max_bytes) const
{
    const auto& slot = array_observation_source(element_id, port).first;
    if (slot.committed_step_ == 0) return std::unexpected(ArrayPoolError::InvalidLease);
    return slot.published_.lease.admit(admission, max_slots, max_bytes);
}

std::optional<std::uint64_t> NodeRuntime::committed_array_step(const std::string& element_id, std::size_t port) const
{
    const auto& slot = array_observation_source(element_id, port).first;
    if (!slot.published_ || slot.committed_step_ == 0) return std::nullopt;
    return slot.committed_step_;
}

std::expected<CommittedArraySample, ArrayPoolError> NodeRuntime::try_retain_array_output(
    const std::string& element_id, const std::size_t port, const ArrayPool::Retention& retention) const
{
    const auto [slot, rate] = array_observation_source(element_id, port);
    auto value = slot.try_retain(retention);
    if (!value) return std::unexpected(value.error());
    return CommittedArraySample{rate, slot.committed_step_, std::move(*value)};
}

SignalType NodeRuntime::output_type_of(const std::string& element_id, std::size_t port) const {
    const auto& output = output_port(element_id, port);
    if (output.array_descriptor) throw std::invalid_argument("Array output is unavailable through scalar observation.");
    return output.type;
}

SignalType NodeRuntime::output_type_of_instance_uuid(const std::string& element_instance_uuid, std::size_t port) const {
    return output_type_of(element_id_of_instance_uuid(element_instance_uuid), port);
}

void NodeRuntime::require_output_type(const std::string& element_id, const std::size_t port, const SignalType expected) const {
    const auto actual = output_type_of(element_id, port);
    if (actual != expected) {
        throw std::invalid_argument("Output " + std::to_string(port) + " of '" + element_id + "' has type " +
                                    std::string(signal_type_name(actual)) + ", not " +
                                    std::string(signal_type_name(expected)) + ".");
    }
}

RealValue NodeRuntime::real_output_of(const std::string& element_id, std::size_t port) const {
    return output_of<SignalType::F64>(element_id, port);
}

RealValue NodeRuntime::real_output_of_instance_uuid(const std::string& element_instance_uuid, std::size_t port) const {
    return real_output_of(element_id_of_instance_uuid(element_instance_uuid), port);
}

ComplexValue NodeRuntime::complex_output_of(const std::string& element_id, std::size_t port) const {
    return output_of<SignalType::C64>(element_id, port);
}

ComplexValue NodeRuntime::complex_output_of_instance_uuid(const std::string& element_instance_uuid, std::size_t port) const {
    return complex_output_of(element_id_of_instance_uuid(element_instance_uuid), port);
}

std::size_t NodeRuntime::step_count() const {
    return step_count_;
}

NodeRuntime::NumericalDiagnostics NodeRuntime::numerical_diagnostics() const {
    NumericalDiagnostics total;
    for (const auto& domain : domains_) {
        if (!domain.coupled_stages.empty()) total.accepted_steps += domain.steps;
        for (const auto& stage : domain.coupled_stages) {
            const auto& value = stage.diagnostics;
            total.failed_steps += value.failed_steps;
            total.base_derivative_vectors += value.base_derivative_vectors;
            total.trial_derivative_vectors += value.trial_derivative_vectors;
            total.pure_element_evaluations += value.pure_element_evaluations;
            total.stage_residual_evaluations += value.stage_residual_evaluations;
            total.jacobian_probes += value.jacobian_probes;
            total.line_search_trials += value.line_search_trials;
            total.solver_iterations += value.solver_iterations;
            total.max_last_normalized_residual = std::max(total.max_last_normalized_residual,
                                                          value.max_last_normalized_residual);
            total.scratch_payload_bytes += value.scratch_payload_bytes;
        }
    }
    // Count domain samples once per domain, even when it solves several regions.
    return total;
}

} // namespace s7
