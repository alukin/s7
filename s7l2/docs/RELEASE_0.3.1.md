# S7 0.3.1 — parameter and sampling-rate sweeps and numerical correctness

**Regular release · HOLD pending final candidate qualification and maintainer GO.**
The [work plan and evidence ledger](RELEASE_0.3.1_WORKPLAN.md) records the
2026-12-29 qualification of `6b13af7`. Subsequent sweep changes and the
release documentation belong to the final candidate's qualification. The
[0.3.0 preview](RELEASE_0.3.0_NOTES.md) remains the published baseline.

The [release notes](RELEASE_0.3.1_NOTES.md) summarize the features and how to use them. Parameter sweeps, sampling-rate sweeps and the numerical acceptance gates use the existing examples and research fixtures. Qualification requires evidence from the release candidate. This milestone follows the [roadmap](RELEASE_ROADMAP.md) and the 0.4.0 compiler GO decision.

## Changes for this release

- Studio and `s7runtime simulate` can sweep model sampling rates and parameter combinations at a shared duration. Saved results retain each exact rate, expected sample count and completion.
- Core numerical paths support optional F128 real and C128 complex signals. The registry review accounts for 219 modes, including fixed-width roles. The default remains F64.
- Gauss–Legendre uses tighter F64 stage acceptance and reports the controlling residual when a solve fails. The five qualified nonlinear cases meet their published budgets, at the measured cost of additional Newton work on those cases.
- Implicit trapezoid can recover narrow F64 rounding cycles by verifying the midpoint against the original residual. The recovered 10 Hz pendulum still exhibits false rotations.

## Studio units

Use **Duration (s)** and **Sampling rate (Hz)** consistently for Run, Run Sweep and results. Derive step counts internally using the existing Run duration rule. Require no manual conversion to steps or reciprocal intervals. Keep fixed-count operation available in the CLI. Verify this contract in S1 and S2.

## Mandatory release gates

| Gate | Required outcome | Pinned candidate `6b13af7` |
| --- | --- | --- |
| [S1](RELEASE_0.3.1_WORKPLAN.md#s1) | Studio and CLI sweeps reproduce isolated runs, including saved results and fresh state | PASS |
| [S2](RELEASE_0.3.1_WORKPLAN.md#s2) | Studio and CLI sampling-rate sweeps reproduce independent runs at equal model duration or equal step count, including saved results | PASS |
| [N1](RELEASE_0.3.1_WORKPLAN.md#n1) | F64 Gauss improves all five measured losses and retains stiff convergence, diagnostics and rollback | PASS |
| [N2](RELEASE_0.3.1_WORKPLAN.md#n2) | Trapezoid detects rounding cycles and recovers only verified narrow F64 cycles | PASS |
| [N3](RELEASE_0.3.1_WORKPLAN.md#n3) | Every applicable core element, including every integrator, summator and multiplier, supports opt-in F128 through the complete numerical path | PASS |
| [N4](RELEASE_0.3.1_WORKPLAN.md#n4) | Independent analytic and discrete controls qualify F64 and F128 across rates and horizons | PASS |
| [R1](RELEASE_0.3.1_WORKPLAN.md#r1) | Candidate builds, regressions, performance, packaging, documentation and compiler handoff verified | PASS |

The candidate meets all five Gauss error budgets and both stiff one-ULP
checks. Its clean harmonic and nonlinear measurements, strict 219-mode
F128 review, package checksums and platform results are recorded in the
[candidate evidence](RELEASE_0.3.1_WORKPLAN.md#local-candidate-6b13af7).

The [numerical results index](NUMERICAL_RESULTS_INDEX.md) includes the
later development rerun and its step-input and hybrid experiments.

**Release decision.** Every row must PASS on the candidate with linked evidence. OPEN, FAIL, blocked, skipped or inconclusive mandatory checks mean HOLD. Record a maintainer GO before tagging or publishing. Reopen affected gates after changes. A missing backend or a silent downgrade cannot qualify as F128 support.

## Numerical contract

F64 stays the default. Preserve saved type names, graph causality, startup, held inputs, publication and rollback. A corrected solve may change numerical values. Document those differences and retain the original baselines. F128 means binary128 with 113 significand bits throughout the selected path. Selection is optional for users and implementation is mandatory for this release. Every core element must be accounted for. Require F128 for real numerical paths and C128 for corresponding complex paths, including array payloads. Retain Boolean, index, count and fixed-format roles. Plugins may opt in. Reject unsupported connections explicitly. Preserve lower-precision behavior.

Use the [numerical recommendations](../../s7_numeric_correctness/RECOMMENDATIONS.md) and [completed study](../../s7_numeric_correctness/REPORT.md) as the evidence base. Qualify specific models, observables, time horizons and rates. Never infer physical correctness from completion alone.

The [hybrid study](../../s7_numeric_correctness/HYBRID_SYSTEMS.md) proceeds independently. General arbitrary precision, new Gauss derivative operators, compiler implementation and changes to causal scheduling are outside this release.
