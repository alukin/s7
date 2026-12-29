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

Update this ledger and the [release matrix](RELEASE_0.3.1.md) together. For each entry record revision, environment, exact commands, expected and observed results, evidence paths, open failures and next action. Tie final evidence to the candidate SHA and artifact hashes. Keep historical comparisons distinct from current results.

### Published release 9e36387

The maintainer approved publication of
[`v0.3.1`](https://github.com/alukin/s7/releases/tag/v0.3.1) on December 29,
2026. The tag points to `9e36387a0afa5ea9d06bb9e03fedfe18da8f39c1`.
The public release contains eight binary artifacts and
[`SHA256SUMS`](https://github.com/alukin/s7/releases/download/v0.3.1/SHA256SUMS).
GitHub's digests matched the qualified local files.

- [Headless CI](https://github.com/alukin/s7/actions/runs/52481561957)
  passed 229 CTest entries. The Fedora Release build passed 319 entries
  across the full suite, a separate transport check and 23 reruns with
  the Python HTTP/2 test dependency available.
- Fedora 45 and Ubuntu 26.04 each passed 33 fresh, 20 minimal and 30
  0.3.0 upgrade checks. Installed Studio reproduced all 480 stereo PCM
  frames in the GStreamer check on both distributions.
- The Linux and Windows bundles passed 115 and 21 relocation checks.
  Windows also passed eight focused CTests under Wine. Both portable
  bundles reproduced the binary128 sweep byte for byte.
- The `gauss`, `nonlinear`, `width` and `sweeps` release modes passed.
  The F128 registry accepted 214 verified modes and five fixed-width roles.

The development-host evidence is in
`/home/al/projects/s7-031-release.sWQZFQTK/`. See
`qualification-summary.json`, `checks/` and `github-published.json`.

### 2026-12-29 numerical development rerun

The [numerical results index](NUMERICAL_RESULTS_INDEX.md) records the native
Release rerun at `97c16da`, the added F64/F128 step tests, and the RC
relay-feedback experiment. The [validation matrix](NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun)
gives the commands and evidence locations. The
[published release record](#published-release-9e36387) gives final
artifact qualification and the release decision.

### 2026-12-28 development evidence

The clean `ed6f0645584146266d0ef6140d92a8e757ab9971` baseline was built in a
detached worktree on Fedora 45 x86-64 with GCC 16.2.1, CMake 4.3.0 and
`-O3 -DNDEBUG`. The numerical scorer used python-flint 0.9.0 and NumPy 2.5.5.
The [release check](../tools/release/README.md#numerical-evidence-for-031)
recorded the toolchain, four passing smoke tests, the mixed-width validation
failure, the trapezoid rollback on retry and the five F64 Gauss losses. The raw
traces and summary are in `/tmp/s7-031-baseline.Th0N4H/evidence-verified/` on the
development host. The five baseline maximum errors in work-plan budget order
were approximately `1.83e-10`, `7.20e-6`, `7.25e-6`, `6.79e-7` and `6.75e-7`.

On development changes based on `c17cd6f`, the F64 512 Hz harmonic trace had
the same publication hash as the baseline. The F128 harmonic grid qualified
that production graph at 512 through 262,144 Hz over four model seconds.
At 262,144 Hz all 1,048,577 publications were scored. The certified maximum
physical error was at most `1.177e-24`, and the error against the independent
discrete update was at most `1.603e-31`. The last three observed orders were
within `2e-7` of four. The development evidence is in
`/tmp/s7-031-width-final.6lc080/summary.json`. The rest of N4 still requires
the production rate-sweep workflow and further numerical models.

The N3 implementation now includes quoted binary128 parameters, lossless
headless CSV and binary sweep samples, F128 Gauss, F128/C128 Euler substeps,
and wide vector arithmetic. The Windows local-runtime build passed the five
targeted core, coupled integration, vector, observation and CLI tests under
Wine. Its log is in `/tmp/s7-031-win.P2rvEY/ctest-final.log`.

The Linux Release headless build passed 228 of 229 tests with the declared
Python network dependency supplied from an isolated test directory. The one
failure was an assertion expecting the previous vector type diagnostic.
After updating the assertion, the rerun passed. The logs are in
`/tmp/s7-031-native-final.ZiI4rO/ctest.log` and `rerun.xml` on the development
host.

The next batch adds F128 to StateSpace, KalmanFilter, Quantizer, SampleHold
and GridScan coordinates, as well as F128 and C128 to FractionalDelay. Kalman
solves the F128 innovation system directly. Tests cover subnormal covariance,
multi-measurement gain, and retry after a failed local prediction. The delay
control uses the selected signal's component type. GridScan keeps its F64
index, dimension and active ports, which carry exact bounded integers.
The sampling/state-space, type inference and grid smoke tests passed under
Wine. The log is in `/tmp/s7-031-state-space-wine.T371Lw/verified-ctest.log`.
All 229 Linux headless tests passed. A saved F128 StateSpace-to-KalmanFilter
diagram matched the exact binary128 values of all nine recorded samples. The
Linux test and saved-diagram logs are in
`/tmp/s7-031-state-space-native.hGGpxW/` on the development host.

The filter and frequency shifter batch adds binary128 coefficient design
and stability checks to F128 and C128 Biquad and AnalogPrototypeFilter.
C128 FrequencyShifter and ControlledFrequencyShifter use binary128
rotation and a 128-bit phase accumulator. C128 control input is F128.
Both targeted tests passed under Wine. Their log is in
`/tmp/s7-031-filter-shifter-wine.vnUhrD/ctest.log`.

A saved diagram at 1 sample/s matched a 256-bit reference over 3,073
samples. The maximum filter error was `5.03e-35`, and the maximum
shifter component error was `2.70e-32`. Rounding the same parameters to
binary64 made both checks fail. Over 2,049 samples at 48 kHz, both C64
shifters and 23 F64 filter designs matched the `ed6f064` baseline bit
for bit. The reference and comparison scripts and their logs are in
`/tmp/s7-031-filter-shifter-native.KMurDr/`.

The Linux headless suite passed 228 of 229 tests on the first run.
`s7transport_beast_stream_smoke` reported `SEQUENCE_GAP` during parallel
testing and passed on an isolated rerun. The logs are in the same
development directory.

Studio resolved the saved graph's F128 and C128 wires and preserved its
quoted parameters and connections across save and reopen. The headless
binary sweep matched all 3,073 samples bit for bit after the Studio round
trip. See `studio-roundtrip.log` in the same directory.

F128 and C128 Resampler now round the interpolation fraction and its
complement directly from the rational position. The Kaiser filter design
uses binary128 coefficients and accepts quoted attenuation. Linux and Wine
passed the targeted smoke test. An exact rational oracle matched 8,004
positions and 2,008 overflow cases. A saved C128 graph at 3 Hz to 2 Hz
matched the independent impulse reference across all three interpolation
orders with a maximum absolute component error of `1.19e-33`. Rounding
the attenuation to binary64 raised the error to `2.07e-25`. All six C64
order and rate combinations matched the `ed6f064` baseline bit for bit.
The comparison scripts and logs are in `/tmp/s7-031-resampler-native.MTVU8g/`
and the Wine log is in `/tmp/s7-031-resampler-wine.BtErpF/`.

The plugin loader test also verifies that an F64-only plugin runs, its
direct connection to F128 fails validation, and an explicit Convert feeds
the F128 graph with the expected exact result. All 229 Linux headless tests
passed, with the transport smoke test run separately.

The [F128 matrix](F128_COVERAGE.json) compares the declarations of 88 live
registrations with the checked-in review across 183 mode rows. It includes
the built-in schema library and the I/O and network registries, plus
configured F128 and C128 array port specimens. The inventory test passes.
Strict qualification reports 18 verified rows, 3 fixed-width rows, 32
known gaps and 130 pending reviews. Examples of identified gaps include
the F64 schema aliases, file recordings and waveform shape parameters.

Studio scalar recordings now retain F128 payloads through capture, temporary
storage, CSV export and Scope save/reopen. Scope version 3 records each
channel's storage width and Studio continues to read version 2. The new
test checks a mixed-width recording through disk spill with `1 + 2⁻⁸⁰`
and `1e400`. All four targeted Studio tests passed. Their log is in
`/tmp/s7-031-studio-f128.7illAX/studio-ctest.log`.

All 230 Linux headless tests passed, including the inventory check and
the transport test run in isolation. The production F128 Gauss harmonic
grid passed at all ten rates through 262,144 Hz. At the highest rate the
maximum physical error was `1.1765e-24` and the observed orders over the
last three doublings were approximately four. See
`/tmp/s7-031-studio-f128.7illAX/width/summary.json`. The registry gaps and
pending evidence keep N3 and the remaining release gates open.

Waveform phase and shape parameters now accept quoted decimals in F128.
Triangle, pulse and chirp tests cover a sub-binary64 edge or turning point.
The F128 waveform and controlled oscillator phase paths and impulse height
evaluate the resolved rational sample rate in binary128. A saved diagram
matched the independent chirp recurrence over 131 steps with a maximum
absolute error of `2.96e-33`. Rounding the pulse and triangle parameters
to binary64 changed both outputs. All 11 F64 probes matched the
`ed6f064` baseline bit for bit over 4,097 steps.

Plugins can opt into `ElementCreationContext::get_real_as<Real>()` for
bounded binary64 or binary128 scalar parameters. The loader test covers
both the F64-only plugin and a separate opt-in plugin. A strict C++26
build of that opt-in plugin against the installed SDK published the exact
value `1 − 2⁻⁸⁰` on Linux and under Wine. All 230 Linux headless tests
passed, with the transport smoke test run separately. The registry review
now has 28 verified rows, 3 fixed-width rows, 29 gaps and 123 pending
reviews. See
`/tmp/s7-031-waveform-native.6GXFRg/` for Linux evidence and
`/tmp/s7-031-waveform-wine.TAhmqz/` for the two passing Wine tests.

All 18 bundled schemas accept F128 through the instance's `type` setting.
The registered and embedded graphs resolve their internal real ports to
F128, including PID fixed inputs and the equalizer's dB conversion coefficient.
Recording and replay retain F128 and C128 values in compact binary, CSV and
Gnuplot text. The headless runtime replayed all six width and format
combinations byte for byte. The oscillator and frequency meter use the
resolved rational sample rate in binary128, and six F64 probes matched the
`ed6f064` baseline bit for bit over 4,097 steps.

All 230 Linux headless tests, three Studio tests and four Windows smoke
tests under Wine passed. The [registry review](F128_COVERAGE.json) has 149 verified rows,
5 fixed-width rows, zero known gaps and 65 pending mode reviews. It includes
exact binary128 evidence for scalar arithmetic, arrays, and network
boundaries. The pending mode reviews keep strict N3 qualification open.
See `/tmp/s7-031-f128-core.1i6esO/` for the runtime fixtures and test reports.

### Gauss, trapezoid and sweep verification

Development changes are based on `c17cd6fd1e1a22914a6c89b5ac4882274e37be50`.
The Linux evidence uses Fedora 45 x86-64, GCC 16.2.1, C++26 Release
and `-O3 -DNDEBUG`. The evidence directory on the development host is
`/tmp/s7-031-gauss.HNVmpb/`.

The matched N1 F64 builds held the rounding allowance at 16 machine epsilons
and changed both user-scale terms from `1e-12` to `1e-16`. The
`--mode gauss` run scored every saved publication against a certified
reference. Both builds were within one ULP of the rounded stiff endpoint.
Rejection tests verified deterministic retry with restored published state.
Stage acceptance diagnostics now identify the failed block, component, stage,
residual, bound and Newton iteration.

| Gauss case | Rate (Hz) | Previous certified upper bound | Candidate certified upper bound | Budget |
| --- | ---: | ---: | ---: | ---: |
| Duffing A1 | 640 | 1.828361e-10 | 3.594292e-11 | 3.60e-11 |
| Pendulum below | 320 | 7.201234e-6 | 1.287047e-8 | 1.30e-8 |
| Pendulum above | 320 | 7.251624e-6 | 3.107341e-9 | 3.12e-9 |
| Pendulum below | 640 | 6.793003e-7 | 1.192858e-7 | 1.20e-7 |
| Pendulum above | 640 | 6.752686e-7 | 1.172299e-7 | 1.18e-7 |

See `current/summary.json` and `candidate/summary.json` for the matched
command lines, Arb intervals and solver counts. A separate B0 comparison
used CPU 7, two warm-up runs and seven measured repetitions for each
build. The harmonic endpoint stayed bit-identical. The median F64
stepping times changed from 1.28 to 1.45 ms on that harmonic run, 90.99 to
115.25 ms on Duffing and 44.42–83.54 to 57.73–88.24 ms on the four
pendulum runs. See `benchmark-f64.json` for each pair, peak process
RSS and solver work. The CPU was shared with other host work.

The N2 replay used the following command from `s7l2/`.

```sh
evidence=/tmp/s7-031-gauss.HNVmpb
python3 ../s7_numeric_correctness/trapezoid_followup/compare.py --matched \
  --baseline-trace "$evidence/trapezoid-baseline/trace" \
  --trace "$evidence/trapezoid-candidate/trace" --out "$evidence/trapezoid-replay"
```

All 276 pendulum and 36 sensitivity configurations retained bit-identical
shared publication prefixes. Five configuration outcomes changed from
failure to completion. Two 5 Hz sensitivity runs extended from 397 to
482 publications before a later rejection. The minimal fixture matched
the independently rounded endpoint and its nearby control retained the
expected behavior. The recovered 10 Hz pendulum still made 11 positive
odd-π crossings where the analytic pendulum had zero. See
`trapezoid-replay/{minimal-fixture,pendulum,sensitivity}.json` and
`trapezoid-ctest.xml`.

The `--mode sweeps` run reproduced all 29 tuples in six saved diagrams
against fresh standalone runs and reverse-order sweeps in `parameter-sweeps/`.
The Studio GUI sweep tests covered the full RC and PID durations, estimates
reduced from the saved PID traces, result reopening, a CLI recording, and the
10/20/40 Hz duration sweep. The CLI checks also exercised rational rates,
fixed-count runs, a rate-pinned FIR rejection, an explicit resampling
boundary, and v2 F128/C128 payloads below binary64 resolution.
The live-stream cancellation and fresh rerun are recorded in
`sweep-cancellation.json`. Recorded Studio artifacts are in
`gui-sweeps-v2/`. The inspected RC traces, PID surface and rate-response
plot showed the expected values and units. The rate-diagram normalization
and rendering are in `rate-layout/`.

Strict registry qualification now accounts for 88 registrations and
219 mode rows. Of those, 214 have verified arithmetic or representation
evidence, and five preserve a fixed-width role. No gap or pending mode
remains. The Linux JUnit evidence includes `final-linux.xml`,
`precision-sweeps-v2.xml` and `linux-reruns.xml`. The example layout check
passed on rerun after adding the saved layout and index entry. The
transport smoke passed in its isolated run recorded in `linux-beast.xml`.

The `--mode width` run checked F64 and F128 over ten rates at a
four-unit model horizon. Each duration sweep matched the corresponding
standalone publication prefix byte for byte. Endpoint scoring included
the initial sample and the sample at exactly four model seconds. F128
reached `1.176435e-24` maximum Euclidean error at 262,144 Hz, with
fourth order on the last three doublings. F64 reached its smallest upper
bound of `2.829139e-15` at 2,048 Hz on this grid. See
`harmonic-rates/summary.json` for commands, hashes, discrete and physical
scores, wall time and peak process memory.

The nonlinear run scored both widths for the four lifted pendulum
cases, both Duffing cases and both Stuart–Landau cases. The signed
pendulum crossing counts matched the analytic references. The F128
angle error upper bounds were `6.621e-11` and `4.583e-11` at 320 Hz and
`4.138e-12` and `2.864e-12` at 640 Hz, in below/above order. F128
met the stiff one-ULP budget. The logistic controls reproduced the
Euler overshoot at sample three and the trapezoid rejection of the
no-real-root endpoint. See `nonlinear-v2/summary.json`.

The development `--mode full` report is in `full-qualification/summary.json`.
All 229 CTests and the separate transport smoke passed. The report includes
per-publication phase and squared-norm drift for both harmonic widths
and independent binary128 stage-position controls for the nonlinear cases.
Six targeted tests passed under Wine, including the variable-count CLI sweep
and both implicit integrator tests. See `windows-focused-final.xml`.

### Local candidate 6b13af7

The detached candidate is `6b13af7aba3f798d11b26a69fc1f675282f840ef`.
Its build and verification directory on the development host is
`/home/al/projects/s7-031-qualification.arBDcN/`. Fedora and Ubuntu package
manifests record the same clean source inventory. The Studio binaries and
Windows bundle profile report the candidate revision and version 0.3.1.

Native packaging now takes `s7video/packed_frame.hpp` from the core SDK
install. Both SDK packages contain that header. Portable Fedora packaging
uses the verified JPEG XR notice for source RPM `jxrlib-1.4.10-1.fc45.src.rpm`.
An incremental build regenerated the Studio identity and relinked its consumers
on each platform. These packaging fixes leave the numerical implementation
from the development qualification intact.

All eight local package checksums passed. The relocated Linux bundle passed
115 checks. The relocated Windows bundle passed 21 checks under Wine.
Both portable runtimes and the installed RPM and DEB runtimes published the
six exact F128 values in the two-rate smoke fixture. Studio reopened the
recording in the Linux bundle and in the Fedora and Ubuntu installations.
The Windows bundle opened the recording in Studio under Wine. The Wine
capture does not verify chart rendering. The reports and captures are in
the candidate directory.

The native Fedora and Ubuntu packages each passed 33 fresh-install checks,
20 minimal-install checks and 30 upgrade checks from 0.3.0. After the
installed GStreamer test was updated to observe Studio's direct Run action,
each fresh installation reproduced all 480 stereo PCM frames exactly.
The corrected test is a qualification-harness change. The package archives
still correspond to the pinned candidate.

The clean headless build reproduced the six saved parameter sweeps and
both harmonic grids. All twenty trajectory hashes match the development
qualification. In `clean-precision-sweep/summary.json`, the same 2 and 4 Hz
Gauss sweep gives identical F64 traces for the two settings. The F128
recording preserves the exact difference of `2⁻⁸⁰` and its integrated
increments. The `clean-nonlinear/summary.json` report records the
qualified error bounds and signed crossings in both widths, the one-ULP
stiff F128 endpoint and the logistic controls. The focused CTests in
`clean-harmonic/ctest.xml` include the F64 stiff endpoint and rollback.
`clean-trapezoid-replay/` records the 312-case replay against the saved
pre-recovery build. Every shared publication still matches bit for bit.
The clean Studio build passed the six targeted workflows for parameter and
rate sweeps. The cases include the RC CLI recording, the saved PID surface
and its independently reduced estimates, v2 result reload, and linear and
logarithmic rate views. See `fedora-candidate-sweep-gui/results.xml` and the
captures beside it.
All 19 mapped F128 tests passed on the clean candidate. Strict qualification
accepted 214 verified modes and five fixed-width roles. The candidate plugin
loader and Studio scope-lifecycle tests also passed. See
`fedora-f128-qualification.xml` and `fedora-registry-strict.log`.

The Fedora Studio build completed all 318 CTest checks, including the isolated
transport smoke and two targeted reruns from the initial 317-test run. The original
example shard passed its other runnable examples. The corrected harness
runs the observerless rate example through Run Sweep and confirmed the result
completed. The fractional-duration lifecycle test passed in isolation and
with the harness waiting for Studio to re-enable the Run actions. The reports
are `fedora-candidate.xml`, `fedora-transport.xml`,
`studio-bundled-sweep-rerun/results.xml` and
`studio-window-harness-rerun.xml`. The full Studio workflow suite passed
199 cases. Its optional plugin cases ran in dedicated CTests, and physical
hardware scenarios remain opt-in.

The Windows build under Wine passed 229 of 230 CTests after four serial
reruns. The embedded-node test skips on Windows because it forks a POSIX
producer. Two timed-out tests passed in isolation. The two split-listener
tests passed when the host Python HTTP/2 dependency was available. See
`windows-candidate.xml` and `windows-candidate-reruns.xml`.

The artifact checksum list is `archives/SHA256SUMS` in the candidate
directory. The qualification status is PASS for the local candidate.
The release decision remains HOLD pending maintainer GO.

### Typed fixtures for 0.4.0

The native compiler can use these runtime checks as differential fixtures.
The SF09 decision remains in force.

| Fixture | Expected result |
| --- | --- |
| [Binary128 runtime sweep](../s7runtime/tests/simulation_cli.py) | A quoted `1 + 2⁻⁸⁰` survives parsing, weighted sums, products, integration, and serialization. Version 2 retains the same wide samples across distinct exact rates. |
| [Mixed-width Gauss boundary](../../s7_numeric_correctness/rk4_comparison/fixtures/harmonic-f128-boundary.s7diagram) with Gauss states pinned to F64 | Reject the F128 derivative edge with a diagnostic containing both F64 and F128. The numerical runner saves the pinned diagram and its diagnostics. |
| [Coupled integration smoke](../s7core/tests/coupled_integration_smoke.cpp) | Both widths retain the staged startup publication and meet the stiff Padé tolerance. After rejection, state, published ports and completed-step count survive a deterministic retry. |
| [F128 coverage matrix](F128_COVERAGE.json) | Resolve element modes and fixed-width roles before emission. Confirm explicit conversions and reject any unsupported backend width with the element or port identity. |

| Package | Status | Required evidence |
| --- | --- | --- |
| B0 | PASS | Clean study baseline, frozen budgets and reproducible runner recorded. |
| S1 | PASS | Clean CLI tuple comparisons and Studio round trips. |
| S2 | PASS | Clean CLI rate grids, variable-length Studio round trips, standalone parity and time alignment. |
| N1 | PASS | Five certified bounds, stiff case and rejection tests passed on the clean candidate. The matched development builds supply the before-and-after comparison. |
| N2 | PASS | Verified endpoint and 312 matched replays on the clean candidate. |
| N3a–c | PASS | Strict candidate qualification passed all 219 mode rows. |
| N4 | PASS | Clean candidate harmonic and nonlinear checks met the analytic and independent discrete controls. |
| R1 | PASS | Candidate regressions, artifact checksums, installed workflows and compiler handoff verified. Release HOLD pending maintainer GO. |
