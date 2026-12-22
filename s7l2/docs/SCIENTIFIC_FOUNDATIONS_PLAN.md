# Scientific foundations before 0.4.0 — joint work plan

18 December 2026 · [Revised review](SCIENTIFIC_FOUNDATIONS_REVIEW.md) · [Roadmap](RELEASE_ROADMAP.md)

**Functional scope stays frozen until 1.0.0.** Preserve the existing
roadmap. The maintainer approved 0.4.0 compiler development on 2026-12-22
after the independent review. See the [SF09 GO decision](SCIENTIFIC_FOUNDATIONS_EVIDENCE.md#sf09-compiler-entry-assessment). This revision supersedes
the earlier SF00–SF06 numbering. Use the IDs below for new evidence.

## Release boundary

SF00–SF09 cover the supported execution model, its implementation and
the evidence for specific physical predictions. Their decision concerns
entry to 0.4.0. The existing roadmap governs subsequent releases.
No result, experiment, publication or review from the
[optional research track](#optional-fundamental-research) is required
to start 0.4.0 or ship any release, including 1.0.0.

If research exposes a reproducible violation of a supported contract,
track that defect under the ordinary release criteria. Resolving the
underlying theoretical question remains optional.

## Ownership and handoffs

ChatGPT owns the scientific argument, derives expected results before
experiments and assesses what the evidence supports. Codex owns the
repository inventory, executable tests, measurements and reproducibility.
Both write their results into the repository so work can resume in a fresh
session. The lead closes a task only after recording the stated evidence.

| ID | Lead | Start after | Deliverable |
| --- | --- | --- | --- |
| SF00 | Codex | Now | Baseline and evidence inventory |
| SF01 | ChatGPT | Now | Literature and applicability table |
| SF02 | ChatGPT | SF00, SF01 | Mathematical definitions and assumptions |
| SF03 | ChatGPT | SF02 | Conditional proofs and falsification cases |
| SF04 | Codex | SF03 | Runtime conformance report and regression tests |
| SF05 | ChatGPT | SF02 | Physical models and independent predictions |
| SF06 | Codex | SF05 | Numerical comparisons and error budgets |
| SF07 | Codex | SF06 | Reproducible diagram experiments and replay evidence |
| SF08 | Codex | SF04, SF07 | Clean reproduction and independent review record |
| SF09 | ChatGPT | SF08 | Scientific limitations and GO/HOLD recommendation |

SF00 and SF01 can start together. The execution and physics tracks
can proceed independently after SF02. A Codex session stops at a missing
scientific input and records the precise open question. ChatGPT returns
a derivation or a narrower claim. Neither role may silently change a
contract, relax a threshold or count its own work as independent review.

## Operating instructions

Read both repository and s7l2 AGENTS.md, the review and the relevant
contracts. Follow the dependencies above. Target one bounded task per Codex session, allowing
at most five hours. Split by fixture if necessary. Resume from the last
recorded evidence. Reuse existing tests, diagrams and tools. Follow
[tools/ai](../../tools/ai/README.md) for test selection and handoff.
Keep generated runs local. Commit durable tests, derivations and compact
results. No hardware operation without explicit authorization.

Maintain one evidence table beside this plan in
`SCIENTIFIC_FOUNDATIONS_EVIDENCE.md`, created in SF00. For each claim
record its ID, assumptions, source contract, fixture, independent oracle,
acceptance rule, command, tested SHA, environment, result, limitations
and reviewer. Record seed, rates, precision, solver settings, input
hashes and observation indices where applicable. Distinguish proved,
tested, measured, failed, blocked and untested. Never count a skip as a pass.
End each session with the evidence delta and the next unresolved task.

Limit code fixes to reproduced deviations from existing contracts.
Preserve a failing regression first. Keep broader research outside the
release gate. No compiler implementation belongs in this plan.

## SF00 — Codex · Inventory and freeze the baseline

Map the [formal model](../../doc/S7_Formal_Model.md),
[runtime architecture](../../doc/S7_Runtime_Architecture.md),
[simulation semantics](SIMULATION_MODEL.md), [diagram tests](VISUAL_NUMERICAL_TESTS_PLAN.md)
and [0.3.0 evidence](RELEASE_0.3.0_NOTES.md) to actual source, test
names and commands. Inventory the accepted 0.3.0 H8 evidence with its
tested revisions and limits.
Pin the baseline revision and run the relevant headless tests unchanged.

**Done when** every claim below has an evidence row, existing coverage
is credited, and gaps have a reproducer or an explicit missing-evidence
description. Record baseline failures before editing code.

## SF01 — ChatGPT · Establish the scientific context

Limit this task to results needed to justify or delimit current S7
contracts and selected verification cases. Record a short reason for
excluding inapplicable theories. Leave broader comparisons to research.
Build an annotated bibliography in `doc/`. Check primary sources for
discrete dynamical systems, state-space models, synchronous reactive
systems, Kahn networks, synchronous dataflow, denotational semantics,
bond graphs, port-Hamiltonian systems and numerical analysis. Start
with existing [references](INTEGRATOR_REFERENCES.md).

**Done when** each relevant result has a precise citation and locator,
its hypotheses, the corresponding S7 constructs and limits of transfer.
Explain exclusions. In particular, check whether stream determinacy
results apply to bounded buffers and feedback before invoking them.
Separate established results, S7-specific arguments and conjectures.

## SF02 — ChatGPT · Define the mathematical objects

Use SF00 and SF01 to refine the [formal model](../../doc/S7_Formal_Model.md).
Keep three layers explicit. Define element state, `step()`, causal
dependencies, publication and diagram composition. Separately describe
physical quantities and laws, then the numerical map and sample indexing
that connect computations to predictions. Physical time enters through
the model. A closed system can start from initialized state alone.

**Done when** a reader can derive the A/B trace without consulting the
runtime, identify admissible schedules and state which assumptions are
needed to interpret a trace in physical units.

## SF03 — ChatGPT · Establish the local theorem

Using SF02, expand the review's proof in the language-neutral model documentation.
Define admissible schedules, observable traces, initialization, ownership,
activation, direct feedthrough and successful commit. State hypotheses
for existence, uniqueness and order independence separately. Map each
hypothesis to a validator check, runtime invariant or element obligation.
Explain why flattened schemas inherit the result. Identify the boundary
for coupled solves, rate changes, external effects and distributed execution.

**Done when** a reviewer can reconstruct the induction, identify the
assumption violated by immediate publication and distinguish the proof
from empirical coverage. Record unresolved contract conflicts explicitly.

Give Codex explicit expected traces and examples showing why the key
assumptions matter. Flag unproved claims as open. Keep foundational conjectures outside SF03.

## SF04 — Codex · Test scheduling and runtime conformance

### Exercise both execution orders

Implement the review's closed A/B fixture using existing causal memories
and arithmetic. Also use two directly connected
test-only causal memories with arithmetic inside each `step()`. External
arithmetic may finish before staging and mask an early publication defect.
Log each memory's actual input read and the published pair. Use test-only
instrumentation if needed. Force A then B
and B then A in the actual memory update phase. Record the observed
orders. Changing serialization alone may leave the compiled order unchanged.
Compare all four publications and the following publication (−4, 0)
exactly. Check reset and independent instances. Use the in-place variant
only as an independent negative control. Also exercise a nontrivial
feedthrough DAG with two interchangeable branches and fixed external input.

**Done when** both orders ran for both fixtures, full traces match the independent
oracle, and the negative control fails comparison. Reuse regressions for
flattened mixed paths and invalid instantaneous cycles. Report any
unexercised schedule as a gap.

In a disposable test build, suppress immediate restoration of the first
memory output after staging. Verify the direct fixture detects the leak
on the first step where the staged value differs from the published value. Restore the clean build and rerun. Never ship the
mutation. Keep memory storage and staging metadata paired when reordering.

### Trace the implementation

Trace validation, flattening, compilation, publication, evaluation and
staging in the local runtime. Link code paths to SF03. Inspect the existing
[trapezoid](TRAPEZOID_INTEGRATION.md) and [coupled integration](COUPLED_INTEGRATION.md)
tests. Verify that trials do not leak into published outputs or advance
unrelated state. Force a documented nonconvergence case. Check restoration
and restart only to the extent promised by each API.

**Done when** each proof obligation is traced and tested where executable.
For any mismatch preserve a minimal reproducer, fix the demonstrated defect
and rerun affected suites. Escalate ambiguous semantics for review.

## SF05 — ChatGPT · Specify physical predictions

Select existing diagrams for a conservative oscillator and a dissipative
first-order system, preferably LC and RC or equivalent normalized models.
Document how each signal maps to a quantity, its units, signs, parameters,
initial conditions, assumptions and measurable output. Derive continuous
predictions and discrete updates independently of production kernels.
Use [existing numerical work](../../doc/S7_Numerical_Modeling_Test_Plan.md)
and [references](INTEGRATOR_REFERENCES.md) before adding tests.

For each fixture write a prediction sheet with equations, units,
orientation, initial values, rate, observation indices, analytical
solution, discrete oracle, expected order and justified error budget.
Identify a falsifying result. Specify the validity range and separate
ideal laws from measurable approximations. Preserve educational methods
whose expected behavior includes growth or damping.

**Done when** Codex can implement both oracles without extracting expected
values from S7. Commit the predictions before inspecting new run results.

## SF06 — Codex · Compare numerical realizations

Implement the SF05 references independently of production kernels.
For the oscillator compare energy and phase separately. For free decay
compare the time constant and the sign of dissipated power. Compare
each selected method to its own map, including intentional educational
behavior. At fixed physical duration use h, h/2 and h/4 with aligned
samples. Estimate order from log2(error ratio) where meaningful.
Declare error norms, absolute and relative bounds and their derivations
before running. Separate roundoff, iteration error and discretization.
Do not fit thresholds to observed failures.

**Done when** both diagrams have reproducible predictions, measured
numerical errors and justified bounds. Explain non-asymptotic cases.
Include a perturbation such as reversed coupling sign that the checks detect.

## SF07 — Codex · Run canonical diagrams and audit experimental evidence

Run both SF05 saved diagrams end to end. Record fixture hashes, input
parameters, observable ports and deviations from SF06. Distinguish a
wrong connection or sign from a kernel error. If existing fixtures allow,
compare normalized mechanical and electrical oscillators using the same
dimensionless initial conditions. Record the normalization explicitly.

Additional RLC, coupled oscillator, transmission line, pendulum, Lorenz,
feedback and digital filter examples are optional reuse candidates.
No new elements, labs or hardware campaigns are required.

Audit an existing hardware-connected example and its recorded evidence.
Reproduce a deterministic replay where available. Identify the independent
measurement, calibration, uncertainty, alignment and operating range
needed to test a physical prediction. Compare only compatible quantities.
Record missing measurements explicitly. No new device integration.

**Done when** each physical claim is either supported within a quantified
range or explicitly marked unvalidated and excluded from qualified claims.
Independent physical measurements are required for claims of experimental
accuracy. Record the tested revisions and limits of the accepted H8 evidence.

## SF08 — Codex · Reproduce and prepare independent review

Codex reruns the critical cases from a clean checkout and records any
differences. A separate reviewer who did not author the relevant work
checks the proofs and oracles and independently repeats the critical
cases. Record reviewer identity, revision, commands and disagreements.
A second run by the author establishes repeatability only.

Pin the reference fixtures for [future differential tests](RELEASE_0.4.0.md).
Specify exact equality for discrete decisions, initialization, ordering
constraints and exact fixtures. Specify justified per-observable bounds
for approximate outputs. Include failure behavior and first divergence.
Do not implement the compiler here.

**Done when** the evidence table includes the relevant full regression
results, independent findings and dispositions for every discrepancy.

## SF09 — ChatGPT · Assess limitations and compiler readiness

Review the evidence claim by claim. Publish a compact assessment of what
is proved, numerically verified, experimentally supported and still open.
Give the maintainer a GO/HOLD recommendation and record the reviewed
decision in the evidence table. Do not infer approval from task completion.

**GO** requires reviewed SF00–SF08 engineering evidence, reproducible critical tests,
no unresolved contradictions in the qualified local semantics, and
satisfaction of existing prerequisites. Record reviewer, revision, scope,
commands, limitations and decision. Otherwise record **HOLD** with the
failed claim IDs and smallest corrective work. Future compiler agreement
with the runtime cannot replace independent scientific evidence.

New physical measurements and optional examples do not block entry.
Use the accepted H8 evidence within its documented limits. Limit claims of
experimental accuracy to validated physical predictions.

## Optional fundamental research

This separate agenda follows the [scientific question](SCIENTIFIC_FOUNDATIONS_REVIEW.md#open-research-program).
There are no milestone assignments, completion criteria or dependencies
on this track for SF00–SF09. Keep research notes outside the release
evidence table. No product features are authorized by this agenda.

| Question | ChatGPT leads the analysis | Codex supports experiments when requested |
| --- | --- | --- |
| What follows from causality alone? | Define available information and construct examples that separate causal order from assumptions about time and resources. | Reproduce selected traces using existing elements. |
| Which spectral properties are attainable? | Start with causal realizations. Derive bounds under explicit latency, memory and arithmetic assumptions. Compare with established filter theory. | Sweep existing filter fixtures and record passband error, transition width, stopband leakage and delay. |
| When can observations distinguish discrete and continuous models? | Specify competing predictions, observables, uncertainty and a falsifying observation. | Run matched simulations and report detectable differences and limits of resolution. |

For each investigation, preserve the question, assumptions, known results,
derivation, counterexamples and unanswered points. Label simulations and
physical measurements separately. A null result applies only to the
tested conditions. Do not infer a property of nature from a scheduler rule.
