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
