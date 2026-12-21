# Scientific foundations of S7 — revised review

18 December 2026 · [Source baseline](https://github.com/alukin/s7/commit/e0e0b7999d2c91fada5a1ae414e42cee66f37f6c) · [Joint work plan](SCIENTIFIC_FOUNDATIONS_PLAN.md)

## Assessment

The review found no counterexample to the documented local causal model.
The earlier concern about a fundamental defect is withdrawn. This is a
design assessment based on the discussion and repository contracts. It
does not certify runtime conformance or report a new test run.

S7 should let an engineer read a diagram as a physical model, identify
what it predicts and reproduce the evidence for those predictions.
The immediate risk before native compilation is treating the reference
runtime as the sole authority. Two implementations can agree on a mistake.
Qualify the reference against independently derived expectations first.

Product scope stays frozen at the existing [roadmap](RELEASE_ROADMAP.md)
until 1.0.0. The work below concerns existing behavior and evidence.

## Two scientific objectives

S7 has an engineering obligation to establish what a diagram means and
whether the implementation preserves that meaning. For a physical model,
the evidence must also say which predictions were tested, with what
precision and under which conditions. These obligations inform release
decisions.

S7 also exists to investigate a more fundamental question. **If we begin
with causal transformations, what can we derive about signals, spectra
and physical evolution, and which additional assumptions do we need?**
The [open research program](#open-research-program) is independent of
every release decision, including 1.0.0.

## Two primitives

An element's `step()` defines its state transition. Causal dependencies
constrain the order in which transitions may execute. The scheduler may
choose among admissible orders. That choice must preserve the specified
observations. Publication describes which values consumers can read.
It need not introduce another primitive.

For one deterministic local activation write the output and next state as

$$
y_i = G_i(s_i,x_i), \qquad s_i^+ = F_i(s_i,x_i).
$$

For causal memory the published output depends only on prior state.
A stateful element with direct feedthrough can depend on current input.
An index counts transitions in this argument. Physical time, where needed,
comes from the model and its [rate contract](../../doc/S7_Sample_Rate_Model.md).
No assumption about the fundamental discreteness or continuity of nature
is needed to establish the execution rule.

## Closed system with no external source

Take two causal memories with initial state (1, 0), each wired to the
other. Both publish their current states. The update is

$$
(a^+,b^+)=(a+b,b-a).
$$

Neither element has causal priority. The initialized states suffice.
The [formal model](../../doc/S7_Formal_Model.md#closed-ab-example) gives the
derivation and the following oracle.

| Publication | Visible pair | Staged pair |
| --- | --- | --- |
| 1 | (1, 0) | (1, −1) |
| 2 | (1, −1) | (0, −2) |
| 3 | (0, −2) | (−2, −2) |
| 4 | (−2, −2) | (−4, 0) |
| 5 | (−4, 0) | (−4, 4) |

Immediate in-place updates would create an undeclared dependency.
Updating A first in place yields the correct first transition by coincidence
and gives (0, −1) after the second. Updating B first in place gives (0, −1)
after the first transition. These are negative controls for SF04. A diagram with
external arithmetic can also mask a publication leak if all next values
are computed before staging. SF04 therefore tests direct memory-to-memory
reads inside `step()` as well as the standard diagram. The identity
$(a^+)^2+(b^+)^2=2(a^2+b^2)$, where the left side denotes the sum of
squares of the next states, is a secondary check. It cannot detect all
sign or ordering errors. Compare the full trace.

## Why the local argument works

Fix initial state, inputs, rates, activation decisions and arithmetic
semantics. Assume a finite validated flattened graph, single-valued
deterministic transitions, private state, stable published inputs and
no hidden shared effects. Consider successful steps. Treat a coupled
numerical region as one transition only after establishing its contract.

1. Each memory publishes a uniquely determined value from prior state.
2. The remaining instantaneous dependencies form a DAG. Induction on
   dependency depth fixes the inputs and outputs of every enabled element.
   Independent elements can exchange positions without changing these values.
3. With those inputs fixed, each memory stages one uniquely determined
   update. No staged value can change another element's current inputs.
4. Induction on successful steps gives the same boundary trace and state
   for any admissible schedule.

This conditional argument neither guarantees termination of a numerical
iteration nor covers unrecorded device input, cross-host arrival order,
or failure recovery. Observable equality excludes incidental logging order.
Reassociation of floating-point operations requires a separate justification.

[ADR-024](../../doc/S7_Architectural_Decisions.md#adr-024) already gives
nested schemas their flattened meaning. A stateless instantaneous loop is
invalid under the existing rules, even if simultaneous equations have a
unique solution. Retain both as regression coverage. Neither warrants
redesign or a new solver.

## SF04 conformance handoff

The [SF03 theorem](../../doc/S7_Formal_Model.md#local-determinism) applies
to successful ordinary steps in one local rate domain. The obligations below
identify what SF04 should verify against the implementation.

| Premise | Enforcement or obligation | SF04 evidence |
| --- | --- | --- |
| Each required input has one compatible driver. Flattening preserves the effective driver, rate constraints and observation identity. | `flatten_schema` expands each instance under qualified IDs. `ConnectionRulesValidator` checks references, port types and driver counts. The compiler resolves port aliases to the driving output. [Flattening](../s7core/src/flatten.cpp), [validation](../s7core/src/validation.cpp), [compiler](../s7core/src/compiler.cpp) | Reuse `s7core_nested_flattening_smoke` for inlining equivalence, mixed direct/memory paths and an unconnected exposed input. Reuse `s7core_smoke` for type mismatches. |
| The direct graph is acyclic. Each step executes all direct elements in dependency order before ordinary memory updates. | `CycleRulesValidator` rejects direct cycles and direct self-loops. `CausalScheduler` orders the checked graph. The compiler checks the completeness and dependency order of any supplied `causal_order`. [Validation](../s7core/src/validation.cpp), [compiler](../s7core/src/compiler.cpp), [runtime](../s7core/src/runtime.cpp) | Reuse `s7core_causal_order_smoke` and the instantaneous-cycle regressions. Execute the two branch orders below and confirm that a join placed before a producer is rejected. |
| Initial state is defined and each transition is single-valued, with instance-owned state and fixed input and arithmetic semantics. | Element factories and initialization supply state. Elements must use their declared inputs and private history. Validation checks declared structure. Transition determinism, input stability, initialization of scalar outputs and the absence of hidden shared effects are obligations of the element and its execution profile. [Element contract](../s7core/include/s7/element.hpp), [element guide](ELEMENT_DEV_GUIDE.md) | Check first publication, a fresh runtime from the same initial state, and isolation of independent instances. Inspect how the fixture holds external input for each step. Equal probe traces support the selected observables only. |
| Memory updates leave the current publication available to later activations. A successful boundary advances the staged continuation. | `NodeRuntime::step_domain` publishes the current slot, stages each scalar memory output, restores that element's published output before the next activation and advances the staging index on success. Array memory has its own slot path. [Runtime](../s7core/src/runtime.cpp) | Check the exact A/B publications and peer reads below, record actual activation order and run the disposable restoration mutation. Reuse `s7core_array_memory_smoke` for its mixed scalar/array case. |
| The prefix can complete, and probes sample the completed boundary. Coupled solves and retry have their own contracts. | A successful step requires defined, terminating element operations and sufficient resources. Probes read the completed boundary on the stepping thread. Rollback covers the outputs and stages specified by ADR-021, with retry exactness scoped by ADR-029. [Observation service](../s7observe/src/observe.cpp), [ADR-021](../../doc/S7_Architectural_Decisions.md#adr-021), [ADR-029](../../doc/S7_Architectural_Decisions.md#adr-029) | Reuse `s7observe_smoke` and `s7core_step_rollback_smoke`. Under the separate numerical contract, exercise trial isolation and a documented nonconvergence case with the existing trapezoid and coupled integration fixtures. |

For A/B, use F64 in one resolved rate domain. The table gives exact results
for both activation orders. In the diagram with arithmetic outside the
memories, wire the next-A and next-B columns into initialized delays. In
the direct-memory fixture, log the peer input from inside each `step()`
before writing its candidate. Each memory computes its own update using
its current state and that peer input. Compare in chronological order of
completed steps, with the first publication at logical index zero.

| Completed step | Published `(A, B)` | A reads B | B reads A | Staged `(next A, next B)` |
| --- | --- | --- | --- | --- |
| 1 | `(1, 0)` | `0` | `1` | `(1, −1)` |
| 2 | `(1, −1)` | `−1` | `1` | `(0, −2)` |
| 3 | `(0, −2)` | `−2` | `0` | `(−2, −2)` |
| 4 | `(−2, −2)` | `−2` | `−2` | `(−4, 0)` |
| 5 | `(−4, 0)` | `0` | `−4` | `(−4, 4)` |

Check the actual update orders. `build_domain` groups memories by whether
their complete state is published. Use memories in the same group when
exercising both orders. A recurrence that publishes in place gives
`(0, −1)` after the first transition with B first and after the second with
A first. In the restoration mutation, the first wrong read with B first
is A reading `−1` at step 1. With A first, it is B reading `0` at step 2.
The diagram with external arithmetic computes its delay inputs before the
memory phase and can miss that defect. [Runtime](../s7core/src/runtime.cpp)

For the direct-feedthrough DAG, hold `u` at `2, −1, 0, 3` on successive
steps. Branch `L = 2u` and branch `R = u + 3` read the same producer. The
join computes `D = L − R` with the operands wired in that order. Execute
both `producer, L, R, D` and `producer, R, L, D`, after any independent
constant sources. Compare all three columns exactly in F64.

| Completed step | `L` | `R` | `D` |
| --- | --- | --- | --- |
| 1 | `4` | `5` | `−1` |
| 2 | `−2` | `2` | `−4` |
| 3 | `0` | `3` | `−3` |
| 4 | `6` | `6` | `0` |

Two implementation details need review in SF04. The comment on
`Element::step()` describes memory outputs as published together after the
memory phase. For scalar outputs, that boundary commits the staging slot.
The values remain staged until the next step starts. Trace the two points
explicitly against the formal model. [Element contract](../s7core/include/s7/element.hpp),
[runtime](../s7core/src/runtime.cpp)

Scalar inputs bind to output storage. A self-feedback input can therefore
alias the memory's own output while its `step()` runs. The theorem requires
stable current inputs, so an element with such a binding must read the old
value before replacing the output or hold a local copy. The runtime restores
the output after the call. Verify the existing self-feedback fixture and
report any supported element that rereads its changed output through such
a binding. This storage alias is distinct from the cross-element publication
check above.

The proofs cover boundary values under their stated assumptions. Unique
roots for coupled solves, progress on bounded queues, distributed commit
and retry of arbitrary private state or external effects remain outside
the local result and require their profile-specific evidence.

## From diagram to physical prediction

For each selected diagram document the physical boundary, assumptions,
state variables, initial and boundary conditions, units, orientations,
constitutive laws, and the measurable quantity at each observation point.
Mark computational intermediates separately. A choice of signal direction
in a realization alone does not establish physical causation.

For example, orient current into a capacitor in an ideal isolated LC loop.
Then $C\dot v=i$ and $L\dot i=-v$. The two power terms cancel, giving
constant $E=(Cv^2+Li^2)/2$. Given initial voltage and zero current,
$v(t)=v(0)\cos(t/\sqrt{LC})$. These give independent checks on amplitude,
phase, sign and energy. A real bench circuit needs loss and measurement
uncertainty accounted for before applying the ideal prediction.

Keep three questions separate.

| Claim | Evidence | What would falsify it |
| --- | --- | --- |
| Execution respects dependencies | Proof under stated assumptions and forced-order traces | Different boundary values under legal schedules |
| A realization implements its discrete equations | Independent recurrence, startup and failure tests | A trace outside its arithmetic error budget |
| A model predicts an observable | Analytical limits and independent measurements within stated conditions | A reproducible discrepancy beyond model and measurement uncertainty |

For a linear mode with step size $h$, the ideal trapezoidal map
$z=(1+sh/2)/(1-sh/2)$ sends the imaginary axis to the unit circle.
Its phase is $2\arctan(\omega h/2)$ for $s=j\omega$. Unit magnitude
does not imply exact phase. Check finite solver tolerances separately.
Intentional Euler growth or damping in teaching examples can be the
correct discrete result. Preserve these examples and their explanations.

Use the existing [integrator contracts](INTEGRATORS.md),
[implicit solver limits](TRAPEZOID_INTEGRATION.md) and
[numerical test strategy](../../doc/S7_Numerical_Modeling_Test_Plan.md).
A successful replay establishes reproducibility for recorded inputs.
Only a comparison with an independent physical observation can support
an experimental claim. State the limits of each result explicitly.

## Open research program

Start with what an element can know when it performs `step()`. A causal
dependency constrains the information available for that transition.
It does not specify a physical clock, measurement resolution, energy
budget or storage capacity. Introduce each additional assumption
explicitly and ask which conclusions depend on it.

Three different questions arise even for one filter.

1. **Mathematical existence.** Does an object with the specified
   response exist in the chosen mathematical space?
2. **Physical realization.** Can a system produce the required output
   using information available by the output deadline, within stated
   resource limits?
3. **Experimental distinguishability.** Can a specified experiment
   distinguish that system from another with finite observation time,
   bandwidth, resolution and noise?

### A rectangular low-pass response

Consider a nontrivial ideal low-pass filter with unit gain and zero
phase in the passband and zero response elsewhere. With angular cutoff
$\omega_c$, its continuous-time impulse response for $t\ne 0$ is

$$
h(t)=\frac{\sin(\omega_c t)}{\pi t}.
$$

For discrete time with $0<\Omega_c<\pi$, the corresponding inverse
discrete-time Fourier transform for $n\ne 0$ is

$$
h[n]=\frac{\sin(\Omega_c n)}{\pi n}.
$$

Both have nonzero values arbitrarily far into the negative half-axis.
No finite delay makes either impulse response causal. Changing the
index from real to integer leaves this obstruction intact. The example
answers a specific realizability question for linear time-invariant
filters. It does not establish that continuity itself violates causality.

Reverse the experiment. Begin with a causal filter, fix its allowed
latency and memory, then derive the attainable frequency response.
Vary one constraint at a time. Distinguish an exact zero in the model
from a residual below a measurement floor. Report the bound supported
by the experiment, including the frequencies actually tested.

### What remains open

Which properties follow from causal order alone? Which require a choice
of physical time, linearity, stability, precision or available energy?
Under what observation protocols can a discrete evolution and a
continuous model be distinguished? Agreement within an instrument's
resolution leaves their behavior outside that resolution undecided.

Use existing theories to identify known results and their assumptions.
Record competing hypotheses and possible counterexamples separately
from verified S7 contracts. The [research track](SCIENTIFIC_FOUNDATIONS_PLAN.md#optional-fundamental-research)
can proceed, pause or change direction without delaying a release.
