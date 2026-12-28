# S7 0.3.1 Codex work plan and qualification record

Read the [release contract](RELEASE_0.3.1.md), applicable AGENTS.md files, [simulation model](SIMULATION_MODEL.md), [integrators](INTEGRATORS.md), [coupled integration](COUPLED_INTEGRATION.md), [trapezoid](TRAPEZOID_INTEGRATION.md) and [numerical recommendations](../../s7_numeric_correctness/RECOMMENDATIONS.md). Implement and test in bounded sessions of up to five hours. Begin with B0. Resume from the ledger. Preserve unrelated work and historical evidence. Do not tag or publish.

## B0 — Baseline and test harness

Record clean source revision, local changes, compiler, platform, flags, floating-point environment, dependencies and build commands. Use a separate worktree for the unchanged numerical study at `ed6f0645584146266d0ef6140d92a8e757ab9971`. Capture current diagnostics, supported type combinations, default F64 traces and cost before changes. Preserve the existing mixed-width Gauss rejection fixture. Freeze grids, reference uncertainty, budgets and performance comparison procedure before candidate scoring. Keep raw traces outside Git.

Create a repeatable candidate runner with a quick regression subset and full release mode. Run actual compiled S7 graphs, check all scored publications including the initial state and reject truncated, nonfinite or shifted traces. Separate validation rejection, runtime failure, discrete mismatch and physical error. Exercise both declaration orders, independent reruns and rollback where applicable. Use independently computed references. Keep baseline scripts that patch solver variants isolated from candidate scoring.

## S1

**Studio interface for S1 and S2.** Reuse the [ordinary Run configuration](STUDIO_USER_GUIDE.md) controls and duration conversion for all sweeps. Replace the editable steps-per-run field with **Duration (s)**. Initialize from Run Configuration. Show **Sampling rate (Hz)** for a single rate or enable a list or range in Hz. Use Hz for endpoints and linear increments, dimensionless factors for geometric spacing. Allow fractional seconds and fractional Hz. No user calculation of step counts or dt. Keep any step count read-only in diagnostics.

Use seconds for model-time progress, measurement windows, trace axes, cursors and time differences. Label the sampling-rate axis, run selector, legends and summaries in Hz, including after reopening results. Preserve the units of other swept parameters. Distinguish model duration from wall-clock time. Verify the entire workflow with Studio screenshots.

**Parameter sweeps.** After B0 run all six [documented sweep examples](../examples/sweeps/README.md) through the CLI. Match every parameter tuple to an isolated fresh run by tuple identity, sample count, initial publication and trace. Repeat in reverse order. Check multi-axis cardinality, parameter isolation, invalid values, cancellation and rerun. No stale or incomplete result may appear as a completed run.

In Studio run the RC and PID surface examples, inspect traces, response estimates and slices, save and reopen results, then open CLI output. Compare parameters and selected estimates against independently reduced traces. Record screenshots and numeric evidence. Repeat a supported numerical sweep in both widths after N3, including a sub-F64 parameter difference. Check machine-readable precision separately from viewer rendering.

## S2

**Sampling-rate sweeps.** Extend the S1 engine with one model-rate axis in Studio and the headless CLI. Follow the [sample-rate contract](../../doc/S7_Sample_Rate_Model.md#81-one-model-time-rate-per-run). Each point is a fresh experiment with a constant rate. Keep `step()`, scheduler semantics and physical parameters unchanged. Never vary the rate during a run.

### Define and execute

- Support explicit positive rational Hz lists, linear ranges and geometric sequences (especially doubling). Use exact checked rate arithmetic. Preview the resolved rates in Hz, duration in seconds, run count and storage estimate. Reject nonpositive rates, duplicate equivalent rates, conflicting overrides such as a simultaneous CLI `--dt`, nonterminating ranges and overflow before execution.
- Combine rates with ordinary parameter axes as a deterministic Cartesian product. Persist the specification in the diagram. Rebuild or equivalently re-resolve every tuple from pristine state, including rate-derived coefficients and explicit resampler ratios. Preserve pinned rates, sample-count delays and fixed discrete coefficients. Flag quantities whose physical interpretation changes. Fail incompatible rate constraints before stepping with the tuple, element and conflicting rates. Do not retune hardware or insert resampling.
- **Equal requested duration.** Run each tuple for the same requested T seconds. Execute only complete steps at or before the boundary, N = floor(T × f), using exact rate arithmetic and the same conversion as ordinary Run. No extra endpoint call. Retain short-run warnings. Flag any rate yielding zero steps before starting and show the minimum usable duration in seconds. Show the requested duration and last completed step time N/f where they differ.
- Keep fixed-count sweeps available via CLI `--steps`. Add a mutually exclusive duration option in seconds for parity with Studio. Preserve legacy fixed-count recordings. Keep the [v1 format](../s7observe/include/s7/sweep_results.hpp) timestamps k/f for one-based k. Distinguish completion time from the initial state published on the first call. Verify a known event and startup against ordinary Run without shifting traces to manufacture an endpoint.

### Results and acceptance

1. Version the result layout for unequal lengths. Save each exact rate, tuple, expected and actual publication counts, horizon mode, measurements and completion state. Read historical v1 files unchanged. Bound allocations, reject truncated data and preserve cancellation semantics. Avoid padding, truncation and implicit interpolation.
2. Overlay traces on elapsed model time and evaluate per-run instruments over explicitly defined windows. Compare common timestamps exactly where available. Plot response versus Hz with an optional logarithmic axis and a second parameter as a surface or slice. Label units. Never compare equal indices as equal times across different rates.
3. Add a runnable oscillator example at 10, 20 and 40 Hz over 2 seconds with two initial amplitudes. Expect six runs with 20, 40 and 80 publications per amplitude. Repeat via CLI with 20 fixed steps and verify completion times of 2, 1 and 0.5 seconds. At 0.125 s and 20 Hz require two complete steps ending at 0.1 s, matching ordinary Run. Match fresh standalone traces, including reverse order, CLI versus Studio and save/reload. Check 44100 Hz and 30000/1001 Hz over aligned spans without drift, an explicit resampler, a pinned-rate conflict, invalid grids and cancellation.
4. In N4 run the harmonic refinement grid through this feature in F64 and F128. Match independent single-rate runs on identical publication boundaries. Preserve the original study horizon and scoring convention. If trace volume exceeds viewer limits, score headlessly in bounded batches and retain compact error-versus-rate data. Include the lifted pendulum on both sides of the separatrix as a combined parameter/rate sweep.
5. Record commands, fixture paths, expected counts, per-rate errors, Studio screenshots and file round-trip checks. Update CLI help, the Studio guide and sweep examples. Keep solver accuracy verdicts separate from sweep reproducibility.

## N1

**Gauss stage acceptance.** After B0 reproduce the [five losses and stiff control](../../s7_numeric_correctness/rk4_comparison/LOSS_INVESTIGATION.md). Evaluate the scaled residual at the accepted iterate. Distinguish success, stagnation, line-search failure, nonfinite values and exhaustion. Report controlling region, component, residual, bound and iteration count on failure. Test the 10⁻¹⁶ absolute and relative settings with 16ε allowance first. Preserve the stiff case. A small correction alone cannot authorize commit.

The shipping F64 defaults must meet these proposed ceilings on the original equations, grids, initial conditions, horizons and scoring rules. They round the successful study variant upward. Use certified upper bounds and retain the same-equation RK4 comparison.

| Fixture | Rate | Maximum error |
| --- | ---: | ---: |
| Duffing A=1, larger normalized position or phase error | 640 Hz | 3.60 × 10⁻¹¹ |
| Lifted pendulum below / above, angle in radians | 320 Hz | 1.30 × 10⁻⁸ / 3.12 × 10⁻⁹ |
| Lifted pendulum below / above, angle in radians | 640 Hz | 1.20 × 10⁻⁷ / 1.18 × 10⁻⁷ |

Require correct signed sampled crossings, the large-state stiff Padé endpoint within one F64 ULP, coupled smoke tests and unchanged published ports and completed count after rejection and retry. Record Newton work and runtime deltas. Investigate any missed budget before changing a default.

## N2

**Trapezoid rounding cycles.** After B0 reproduce the [minimal fixture and prototype](../../s7_numeric_correctness/trapezoid_followup/README.md). Distinguish a repeated representable two-cycle from ordinary nonconvergence. After ordinary iteration fails, allow midpoint recovery only for finite all-F64 stages with bitwise recurrence in every component. Check distance to both endpoints and recompute every original discrete residual at the midpoint under the existing tolerances. Stage only a verified endpoint. Restore trial state on failure.

Match the independently rounded endpoint in the saved minimal pendulum fixture. Keep the one-ULP neighbor unchanged. Reject wide cycles, failing residuals and divergent steps with rollback and deterministic retry. Retain the original rejection as a baseline test and update only cases proven recoverable. Replay the 276 pendulum and 36 sensitivity configurations against a matched build differing only in this fix. Require identical common prefixes and explain every changed outcome. The recovered 10 Hz run still has false rotations. Record that physical failure explicitly.

## N3

**Core-wide F128 support.** After B0 inventory all core registrations, factories, aliases, modes and array variants. Start at the [built-in registry](../s7core/src/builtin_element_registry.cpp) and follow delegated registrations. Include built-ins in separate libraries. Classify by ownership, not by the location of the registration code. Plugin-defined elements have optional F128 support.

### N3a — Coverage and representation

Generate a checked-in matrix keyed by element and mode with port roles, dimensions, current and required widths, parameter and internal types, construction paths, test IDs, result and evidence. Compare it automatically to the live registry. Fail on missing entries, untested numerical modes, unsupported applicable widths or unreviewed exclusions. Existing support needs proof too.

- Every real numerical input, output and internal data path must support F128. Use C128 with binary128 components for complex data. Cover scalar and array elements. Preserve integer counters, Boolean decisions, indices, shapes and mandated encoding widths. For example a comparator must distinguish F128 operands even when its output is Boolean. Require a contract citation and a test for each intrinsically fixed role. A current F64 implementation is never an exclusion.
- Use existing `s7::float128_t` and `s7::math`. Audit math wrappers, literal construction, conversions, reductions, initial conditions, coefficients, delay buffers, state snapshots, phase, compensation and intermediate values. Prove binary128 properties. Avoid double intermediates and platform-dependent assumptions about long double.
- Preserve precision from diagram and sweep parameter entry through parsing, validation, factory creation, execution, observation, machine-readable export and reload. Test exact round trips with values beyond 53 bits. Keep presentation-only rounding isolated. Document explicit precision boundaries. Existing F64 diagrams must still select F64 by default.
- Test a plugin without F128. Its existing graphs must work, unsupported F128 connections must fail validation and an intentional explicit conversion must work. No mandatory plugin upgrade or implicit narrowing. Verify advertised widths of opt-in plugins used in qualification.

### N3b — Arithmetic and state

Implement missing paths in small independently tested batches. Use registry-driven positive and negative fixtures in addition to direct C++ unit tests. Set δ = 2⁻⁸⁰. Require exact results for (1 + δ) − 1 = δ and 2 × (1 + δ) − 2 = 2δ in F128. Run through serialized graphs with the low bit introduced separately at inputs, weights, factors and state. Inject deliberate F64 narrowing and prove the tests fail.

1. Cover Adder, weighted signed sums, Accumulator, Multiply, factors, Gain, Divider and all remaining arithmetic and math operations. Test cancellation, multi-input handling, overflow policies, finite checks and domain errors.
2. Cover forward Euler including simultaneous substeps 1–32, backward Euler, sampled and implicit trapezoid, symplectic, controlled reset modes and Gauss–Legendre. Check startup and feedthrough separately. Test state increments below an F64 ULP, pinned and rate-derived intervals, reset, held sources and rollback. Repeat coupled tests across supported region shapes and downstream dependencies. Preserve validation limits unrelated to precision.
3. Carry the selected width through stage storage, tableau constants, derivative operators, Jacobians, linear solve, residual normalization, tolerances and rounding floors. Derive F128 acceptance scales independently. Keep homogeneous regions and reject accidental mixed-width edges. Add a valid all-F128 counterpart to the [mixed-width fixture](../../s7_numeric_correctness/rk4_comparison/fixtures/harmonic-f128-boundary.s7diagram). Recheck N1 and N2 after integration.

### N3c — Complete the registry

Work through sources, oscillators, comparators, switches, control, delay, filters, resampling, state-space, estimation, complex transforms, converters, arrays and every remaining matrix row. Check threshold ties and adjacent values, long-lived state, reconstruction and shape errors where applicable. Use exact checks for representable operations and independently bounded high-precision references for approximate functions. Freeze per-operation tolerances before scoring. A port declaration or successful compile alone does not pass. Exercise a mixed graph spanning source, arithmetic, integration, control and observation. Test Studio authoring, save, reload and execution. Attach the final matrix with zero uncovered core elements.

## N4

**Numerical qualification.** After N1–N3 rerun S1 and the [rate](../../s7_numeric_correctness/rk4_comparison/HIGH_RATE.md) and [width](../../s7_numeric_correctness/rk4_comparison/ARITHMETIC_WIDTH.md) grids using production graphs. Keep independent native controls separate. Decode F128 traces losslessly and verify the decoder against exact dyadics, signs, subnormals and nonfinite values. Score every publication against both the analytic trajectory and the independent discrete update. Report rate, horizon, precision, physical error, discrete error, phase, invariants, runtime and memory.

- Harmonic oscillator on the original grid through 262144 Hz. Require F128 Gauss observed order 3.8–4.2 over the last three doublings and maximum Euclidean error below 2 × 10⁻²⁴ at the highest rate on the original horizon. These are proposed acceptance budgets based on the native control. Characterize the F64 error minimum without prescribing its location.
- Verify the stiff equilibrium against the width-specific Padé update within one ULP. For both lifted pendulum launches at δ = ±10⁻⁵ over 100 units, require the analytic signed crossing counts and N1 angle ceilings at 320 and 640 Hz in both widths. Compare F128 against the independent binary128 controls and investigate lost convergence. Repeat Duffing and Stuart–Landau phase checks. Retain the logistic and coarse pendulum negative controls.
- Reproduce from a clean build. Publish compact machine-readable scores, commands and reference bounds. Separate changes in arithmetic, stage convergence, model representation and discretization. No general accuracy claim based on a single grid.

## R1

After S1, S2 and N1–N4, build headless and Studio Release candidates. Run full CTest, existing coupled, trapezoid, linear-example and scientific-foundations regressions, plus the new full qualification runner. Check default F64 workloads against B0 with identical build flags, warm-up and seven repetitions. Report medians, memory, solver work and any changed outputs. Resolve unexplained regressions and document the measured cost of stricter solves and F128.

Use the [release tooling](../tools/release/README.md) and [prior qualification](RELEASE_0.3.0_WORKPLAN.md) for packaging. Verify version metadata, checksums, clean install, launch, sweep reload and F128 numerical smoke tests for each distributed target, including Linux and Windows. Update the user guide, element help, numerical support tables, validation matrix and release notes. Hand the 0.4.0 compiler team typed fixtures and expected diagnostics. Preserve the SF09 decision.

## Status ledger

All work is pending. Update this ledger and the [release matrix](RELEASE_0.3.1.md) together. For each entry record revision, environment, exact commands, expected and observed results, evidence paths, open failures and next action. Tie final evidence to the candidate SHA and artifact hashes. Keep historical comparisons distinct from current results.

| Package | Status | Required evidence |
| --- | --- | --- |
| B0 | OPEN | Baselines, frozen manifest and runner |
| S1 | OPEN | Tuple comparisons and Studio round trips |
| S2 | OPEN | Rate grids, variable-length round trips, standalone parity and time alignment |
| N1 | OPEN | Five certified bounds, stiff case and rejection tests |
| N2 | OPEN | Endpoint, negative controls and replay diff |
| N3a–c | OPEN | Registry coverage, precision tests and plugin boundaries |
| N4 | OPEN | Full-width traces, independent scores and convergence |
| R1 | OPEN | Candidate test logs, package checks and release decision |
