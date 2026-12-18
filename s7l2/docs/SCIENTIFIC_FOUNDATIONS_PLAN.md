# Codex work plan — scientific foundations before 0.4.0

18 December 2026 · [Revised review](SCIENTIFIC_FOUNDATIONS_REVIEW.md) · [Roadmap](RELEASE_ROADMAP.md)

**Entry condition for 0.4.0 development.** Complete SF00–SF06 and
record a reviewed decision before beginning native compiler work.
All tasks start open. This plan adds no product features. Keep the
existing roadmap scope frozen until 1.0.0. Preserve planned milestones.
Defer new capabilities beyond the freeze. Limit fixes to reproduced
deviations from existing contracts, with a failing regression first.

## Operating instructions

Read both repository and s7l2 AGENTS.md, the review and the relevant
contracts. Work in order, one bounded task per Codex session, targeting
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

## SF00 — Inventory and freeze the baseline

Map the [formal model](../../doc/S7_Formal_Model.md),
[runtime architecture](../../doc/S7_Runtime_Architecture.md),
[simulation semantics](SIMULATION_MODEL.md), [diagram tests](VISUAL_NUMERICAL_TESTS_PLAN.md)
and [0.3.0 evidence](RELEASE_0.3.0_NOTES.md) to actual source, test
names and commands. Check the existing H8 prerequisite separately.
Pin the baseline revision and run the relevant headless tests unchanged.

**Done when** every claim below has an evidence row, existing coverage
is credited, and gaps have a reproducer or an explicit missing-evidence
description. Record baseline failures before editing code.

## SF01 — Establish the local theorem

Expand the review's proof in the language-neutral model documentation.
Define admissible schedules, observable traces, initialization, ownership,
activation, direct feedthrough and successful commit. State hypotheses
for existence, uniqueness and order independence separately. Map each
hypothesis to a validator check, runtime invariant or element obligation.
Explain why flattened schemas inherit the result. Identify the boundary
for coupled solves, rate changes, external effects and distributed execution.

**Done when** a reviewer can reconstruct the induction, identify the
assumption violated by immediate publication and distinguish the proof
from empirical coverage. Record unresolved contract conflicts explicitly.

## SF02 — Challenge schedule independence

Implement the review's closed A/B fixture using existing causal memories
and arithmetic. Use test-only instrumentation if needed. Force A then B
and B then A in the actual memory update phase. Record the observed
orders. Changing serialization alone may leave the compiled order unchanged.
Compare all four publications and the following publication (−4, 0)
exactly. Check reset and independent instances. Use the in-place variant
only as an independent negative control. Also exercise a nontrivial
feedthrough DAG with two interchangeable branches and fixed external input.

**Done when** both orders demonstrably ran, full traces match the independent
oracle, and the negative control fails comparison. Reuse regressions for
flattened mixed paths and invalid instantaneous cycles. Report any
unexercised schedule as a gap.

## SF03 — Check the reference implementation against the proof

Trace validation, flattening, compilation, publication, evaluation and
staging in the local runtime. Link code paths to SF01. Inspect the existing
[trapezoid](TRAPEZOID_INTEGRATION.md) and [coupled integration](COUPLED_INTEGRATION.md)
tests. Verify that trials do not leak into published outputs or advance
unrelated state. Force a documented nonconvergence case. Check restoration
and restart only to the extent promised by each API.

**Done when** each proof obligation is traced and tested where executable.
For any mismatch preserve a minimal reproducer, fix the demonstrated defect
and rerun affected suites. Escalate ambiguous semantics for review.

## SF04 — Verify physical interpretation and numerical realization

Select existing diagrams for a conservative oscillator and a dissipative
first-order system, preferably LC and RC or equivalent normalized models.
Document how each signal maps to a quantity, its units, signs, parameters,
initial conditions, assumptions and measurable output. Derive continuous
predictions and discrete updates independently of production kernels.
Use [existing numerical work](../../doc/S7_Numerical_Modeling_Test_Plan.md)
and [references](INTEGRATOR_REFERENCES.md) before adding tests.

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

## SF05 — Bound experimental claims

Audit an existing hardware-connected example and its recorded evidence.
Reproduce a deterministic replay where available. Identify the independent
measurement, calibration, uncertainty, alignment and operating range
needed to test a physical prediction. Compare only compatible quantities.
Record missing measurements explicitly. No new device integration.

**Done when** each physical claim is either supported within a quantified
range or explicitly marked unvalidated and excluded from qualified claims.
Replay alone cannot qualify physical accuracy. Missing mandatory H8
evidence remains a blocker under its existing contract.

## SF06 — Independent reproduction and decision

Have a reviewer reproduce the critical results from a clean checkout,
check the derivations and run the relevant full regression suites. Pin
the reference fixtures for [future differential tests](RELEASE_0.4.0.md).
Specify exact equality for discrete decisions, initialization, ordering
constraints and exact fixtures. Specify justified per-observable bounds
for approximate outputs. Include failure behavior and first divergence.
Do not implement the compiler here.

**GO** requires reviewed SF00–SF05 evidence, reproducible critical tests,
no unresolved contradictions in the qualified local semantics, and
satisfaction of existing prerequisites. Record reviewer, revision, scope,
commands, limitations and decision. Otherwise record **HOLD** with the
failed claim IDs and smallest corrective work. Future compiler agreement
with the runtime cannot replace independent scientific evidence.
