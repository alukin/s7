// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: LGPL-3.0-or-later

#ifndef S7CORE_INCLUDE_S7_RUNTIME_HPP
#define S7CORE_INCLUDE_S7_RUNTIME_HPP

#include "s7/array_value.hpp"
#include "s7/graph.hpp"
#include "s7/resampler.hpp"
#include "s7/rate.hpp"
#include "s7/trapezoid.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <expected>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace s7 {

class ArrayOutputSlot;

struct CommittedArraySample {
    Rate rate;
    std::uint64_t domain_step{};
    ArrayValue value;
};

// Not thread-safe: step() and every read of outputs or step_count() must run on
// one thread at a time (normally the thread that steps the runtime).
class NodeRuntime {
public:
    struct NumericalDiagnostics {
        std::size_t accepted_steps{};
        std::size_t failed_steps{};
        std::size_t base_derivative_vectors{};
        std::size_t trial_derivative_vectors{};
        std::size_t pure_element_evaluations{};
        std::size_t stage_residual_evaluations{};
        std::size_t jacobian_probes{};
        std::size_t line_search_trials{};
        std::size_t solver_iterations{};
        double max_last_normalized_residual{};
        std::size_t scratch_payload_bytes{};
    };

    explicit NodeRuntime(ExecutableGraph executable_graph);
    // Finish buffered output at a run boundary without resetting the graph.
    void flush_outputs();
    ~NodeRuntime();

    void step();
    // Configure a single-rate scalar round trip before its first step. All
    // ancestors of send run first, including their causal memory. A dependency
    // from receive back into send makes block scheduling invalid.
    void configure_round_trip(const Element& capture, const Element& send,
                              const Element& receive, const Element& playback, std::size_t block_frames);
    void step_block(std::size_t frames, const std::function<void(std::uint64_t)>& committed = {});
    // The thread that last called step() (default-constructed before the first step).
    [[nodiscard]] std::thread::id stepping_thread() const;

    // Model time advanced by one step, in nanoseconds. Unset means the graph
    // has no model-time base (steps are only ordered, not timed).
    void set_model_time_step_ns(std::optional<std::int64_t> step_ns);
    // Local rational model-time base. Every element's resolved rate (declared,
    // seeded or inferred) must equal it; a conflict names the element and
    // suggests a Resampler. Does not change scheduling or element dt.
    void set_model_time_rate(std::optional<Rate> rate);
    // The one rate every element of the graph resolved to, so callers can set
    // model time from the graph; nullopt for an empty graph or mixed rates.
    [[nodiscard]] std::optional<Rate> graph_rate() const;
    // Absolute step/rate, rounded only once to ns; throws on int64 overflow.
    [[nodiscard]] std::optional<std::int64_t> model_time_ns() const;
    [[nodiscard]] std::optional<double> model_time_seconds() const;
    [[nodiscard]] const std::string& runtime_instance_uuid() const;
    [[nodiscard]] const std::string& schema_instance_uuid() const;
    [[nodiscard]] const std::string& element_instance_uuid_of(const std::string& element_id) const;
    [[nodiscard]] const std::string& element_id_of_instance_uuid(const std::string& element_instance_uuid) const;
    [[nodiscard]] SignalType output_type_of(const std::string& element_id, std::size_t port = 0) const;
    [[nodiscard]] SignalType output_type_of_instance_uuid(const std::string& element_instance_uuid, std::size_t port = 0) const;
    // Typed output read; throws std::invalid_argument if the port has another type.
    template <SignalType Type>
    [[nodiscard]] signal_storage_t<Type> output_of(const std::string& element_id, std::size_t port = 0) const
    {
        require_output_type(element_id, port, Type);
        return *static_cast<const signal_storage_t<Type>*>(output_binding_of(element_id, port));
    }
    // Address of an output's storage, valid between steps on the stepping thread.
    [[nodiscard]] OutputBinding output_binding_of(const std::string& element_id, std::size_t port) const;
    // Experimental arrays. Acquire on the stepping thread and hand
    // off the retained lease if needed. InvalidLease includes an empty or
    // uncommitted output. Admission applies after the domain publishes.
    [[nodiscard]] std::expected<CommittedArraySample, ArrayPoolError> try_retain_array_output(
        const std::string& element_id, std::size_t port, const ArrayPool::Retention& retention) const;
    [[nodiscard]] const ArrayDescriptor* array_output_descriptor(
        const std::string& element_id, std::size_t port) const;
    // Refresh an observer's admission against the committed value's backing pool.
    // Use the same slot and byte caps for the lifetime of the admission.
    [[nodiscard]] std::expected<void, ArrayPoolError> admit_array_output(
        const std::string& element_id, std::size_t port, ArrayPool::Retention& admission,
        std::size_t max_slots, std::size_t max_bytes) const;
    [[nodiscard]] std::optional<std::uint64_t> committed_array_step(
        const std::string& element_id, std::size_t port) const;
    // F64 / C64 shorthands for output_of<F64> / output_of<C64>.
    [[nodiscard]] RealValue real_output_of(const std::string& element_id, std::size_t port = 0) const;
    [[nodiscard]] RealValue real_output_of_instance_uuid(const std::string& element_instance_uuid, std::size_t port = 0) const;
    [[nodiscard]] ComplexValue complex_output_of(const std::string& element_id, std::size_t port = 0) const;
    [[nodiscard]] ComplexValue complex_output_of_instance_uuid(const std::string& element_instance_uuid, std::size_t port = 0) const;
    [[nodiscard]] std::size_t step_count() const;
    // Aggregated counters for opt-in coupled regions; existing trapezoid
    // and ordinary elements are deliberately not assigned fabricated counts.
    [[nodiscard]] NumericalDiagnostics numerical_diagnostics() const;

    // ADR-021 restores published outputs after a failed step, not private
    // element state. A failed step after which an element with private state
    // (direct feedthrough, has_state) had already stepped cannot be retried
    // exactly: retrying advances that state again (ADR-029). Conservative: an
    // element whose state is only its output is counted too.
    struct RetryExactness {
        std::uint64_t inexact_faults{};          // failed steps with advanced private state
        std::vector<std::string> last_elements;  // those elements, for the latest such fault
    };
    [[nodiscard]] const RetryExactness& retry_exactness() const { return retry_exactness_; }

private:
    // The element output behind an output of a flattened nested schema.
    [[nodiscard]] const std::pair<std::string, std::size_t>& aliased_output(const std::string& element_id, std::size_t port) const;
    [[nodiscard]] const Port& output_port(const std::string& element_id, std::size_t port) const;
    [[nodiscard]] std::pair<const ArrayOutputSlot&, Rate> array_observation_source(
        const std::string& element_id, std::size_t port) const;

    // Output of a causal-memory element. Its step() writes the next step's
    // value; the runtime stages it and publishes it at the start of the next
    // step, so all outputs read after step() belong to the same step.
    // Raw copies of the output's storage (at most 32 bytes: CI128/C128) in
    // three rotating buffers. staged[staged_index] holds the values published
    // at the start of a step; the step stages its results into the next
    // buffer and switches only after every memory element and coupled trial
    // succeeded. The third buffer still holds the values published by the
    // previous step, which is what the output held before this step's
    // publication: a failed step restores it, and the memory phase restores
    // each element's published value from staged[staged_index], without
    // separate snapshot copies (ADR-021).
    struct MemoryOutput {
        void* value_ptr{};
        std::size_t bytes{};
        std::array<std::array<std::byte, 32>, 3> staged{};
    };

    struct MemoryOutputRange {
        std::size_t begin{};
        std::size_t end{};
    };

    // Output of a causal-order element, snapshotted before causal_order runs
    // so a throwing element leaves no torn step: either every causal output
    // reflects this step, or (on exception) none of them do.
    struct CausalOutput {
        void* value_ptr{};
        std::size_t bytes{};
        std::array<std::byte, 32> snapshot{};
    };

    struct TrapezoidStage {
        TrapezoidIntegration* integration{};
        MemoryOutputRange outputs;
    };
    // Temporary trial storage, restored before any ordinary memory step or
    // observation. Solver failure restores it before propagating the error.
    struct TrialRegion {
        struct Output {
            void* value_ptr{};
            std::size_t bytes{};
            std::array<std::byte, 32> base{};
        };
        std::vector<Output> outputs;
        std::vector<Element*> rhs_execution;
        void add_output(void* value_ptr, std::size_t bytes);
        void capture();
        void restore() noexcept;
        void replay(std::size_t* evaluated = nullptr);
    };
    struct CoupledStage {
        struct StageInput {
            void* value{};
            std::size_t source_stage{};
            std::size_t source_state{};
        };
        template <typename Value>
        struct Work {
            using value_type = Value;
            using Real = std::conditional_t<std::is_same_v<Value, double>, double, float128_t>;
            Work() : step_seconds{} {}
            Real step_seconds;
            std::vector<Value> base, f0, current, endpoint, stage1, stage2, f1, f2;
            std::vector<std::array<Value, 2>> upstream;
            std::vector<Real> probe_magnitude, k, residual, displaced, candidate, candidate_residual;
            std::vector<Real> jacobian, rhs, delta, row_scale;
        };
        ExecutableGraph::CoupledRegion region;
        TrialRegion trial;
        std::vector<std::size_t> memory_output_indices;
        std::vector<StageInput> stage_inputs;
        NumericalDiagnostics diagnostics;
        // Reused numerical buffers; no per-step stage or Jacobian allocation.
        std::variant<Work<double>, Work<float128_t>, Work<std::complex<float128_t>>> work;
        void prepare_storage();
    };
    // Everything one rate domain needs to step (doc/S7_Sample_Rate_Model.md
    // section 8.3). A single-rate graph has one; its step is the whole step.
    struct RoundTrip;
    struct DomainState {
        std::shared_ptr<RoundTrip> round_trip;
        Rate rate{};
        std::vector<Element*> causal;
        std::vector<Element*> memory;
        std::vector<Element*> trapezoid_rhs;
        std::vector<RateChangingElement*> captures;
        std::vector<MemoryOutput> memory_outputs;
        std::vector<MemoryOutputRange> memory_output_ranges;
        // Rollback snapshots of direct outputs: 8-byte values (most signal
        // types) in a tight array without per-output size dispatch; other
        // sizes as records.
        std::vector<void*> causal_outputs8;
        std::vector<std::uint64_t> causal_snapshot8;
        std::vector<CausalOutput> causal_outputs;
        std::vector<ArrayOutputSlot*> array_outputs;
        std::vector<ArrayOutputSlot*> array_memory_outputs;
        std::vector<TrapezoidStage> trapezoids;
        TrialRegion trapezoid_trial;
        std::vector<CoupledStage> coupled_stages;
        std::vector<bool> implicit_memory;
        // Set at the start of the first step, when all three buffers of every
        // memory output are filled with its initial value.
        bool staging_initialized{};
        std::size_t staged_index{}; // 0..2, see MemoryOutput
        std::uint64_t steps{}; // samples this domain has completed
        // Samples due by each model step, precomputed when the model-time
        // rate is set (multi-rate stepping).
        std::optional<resampling::SampleCounter> sample_counter;
        std::uint64_t target{}; // samples due by the current step (interleaved)
    };
    void build_domain(DomainState& domain);
    void step_domain(DomainState& domain);
    void stage_trapezoids(DomainState& domain);
    void stage_coupled(DomainState& domain);
    template <typename Value>
    void stage_coupled_region(DomainState& domain, CoupledStage& stage, CoupledStage::Work<Value>& work);
    template <typename Value>
    void evaluate_derivative(CoupledStage& stage, const std::vector<Value>& state, std::vector<Value>& result);
    template <typename Real>
    void stage_residual(CoupledStage& stage, CoupledStage::Work<Real>& work,
                        const std::vector<Real>& k, std::vector<Real>& result);
    template <typename Real>
    void solve_gauss_legendre(CoupledStage& stage, CoupledStage::Work<Real>& work);
    // Restores every published output of the domain to its pre-step value.
    static void roll_back_step(DomainState& domain) noexcept;

    void require_output_type(const std::string& element_id, std::size_t port, SignalType expected) const;

    ExecutableGraph graph_;
    std::vector<DomainState> domains_;
    // Several domains share a rate (ADR-033): step their samples in time order.
    bool interleaved_{};
    std::atomic<std::thread::id> stepping_thread_{};
    std::optional<Rate> model_time_rate_;
    std::size_t step_count_{};
    // A receiver can change private state before throwing during capture.
    // Earlier captures and the upstream evaluation may already be committed.
    std::exception_ptr delivery_fault_;
    RetryExactness retry_exactness_;
    // Records whether direct elements with private state stepped before a
    // fault: the first `stepped` entries of domain.causal ran (or started).
    void record_fault(const DomainState& domain, std::size_t stepped, std::size_t memory_stepped = 0);
    // Tells the elements the failed sample reached that their next step() repeats it.
    static void notify_repeats(const DomainState& domain, std::size_t stepped, std::size_t memory_stepped = 0) noexcept;
};

} // namespace s7

#endif // S7CORE_INCLUDE_S7_RUNTIME_HPP
