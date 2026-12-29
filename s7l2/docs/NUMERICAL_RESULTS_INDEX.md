# Numerical results index

The latest results cover the 0.3.1 numerical rerun, RC and RLC step inputs,
and the RC relaxation oscillator with sampled relay feedback. The detailed
reports give the fixtures, tolerances, references and reproduction commands.

## 2026-12-29 numerical rerun

Fedora 45 x86-64, GCC 16.2.1, Release. Runtime sources were at `97c16da`.
The harmonic, Gauss and nonlinear checks used the clean revision. The new
step tests and hybrid harness ran from the local development tree. The
published 0.3.1 revision and its checks have their own
[qualification record](RELEASE_0.3.1_WORKPLAN.md#published-release-9e36387).

| Check | Result | Details and reproduction |
|---|---|---|
| Harmonic oscillator, F64 and F128 | F128 Gauss reached `1.176435e-24` maximum Euclidean error at 262,144 Hz and showed fourth-order convergence on the last three doublings. F64 reached its smallest error on the grid at 2,048 Hz, `2.829138e-15`. | [Release precision rerun](NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun) |
| Nonlinear and stiff integration | All five F64 Gauss budgets and all 16 F64/F128 nonlinear budgets passed. The F128 stiff endpoint was within one ULP. | [Release precision rerun](NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun) · [Qualification criteria](RELEASE_0.3.1_WORKPLAN.md#n4) |
| Sweeps, trapezoid replay and F128 coverage | All 29 saved sweep tuples matched the standalone runs. All 312 trapezoid replay cases matched every shared publication. The registry check accepted 214 verified modes and five fixed-width roles. | [Release precision rerun](NUMERICAL_VALIDATION_MATRIX.md#release-precision-rerun) · [F128 coverage matrix](F128_COVERAGE.json) |
| Grid-aligned RC and RLC pulses, F64 and F128 | Both Gauss and independent RK4 converged at fourth order through 1,024 Hz in F128. At that rate the maximum RC errors were `4.647e-16 V` for Gauss and `2.790e-15 V` for RK4. | [Step-response precision](NUMERICAL_VALIDATION_MATRIX.md#step-response-precision) · [CTest source](../s7tests/step_response_precision.cpp) |
| Off-grid RC step | Strict compilation rejected the halfway edge. At 128 Hz, opt-in snapping shifted it to the later sample, contributing `3.899e-3 V` error. F128 Gauss propagation contributed `1.903e-12 V` relative to the snapped edge. | [Step-response measurements](NUMERICAL_VALIDATION_MATRIX.md#native-release-results--2026-12-29) |
| H01 RC relaxation oscillator | Eighty runs agreed with the sampled reference at every publication. Delayed trapezoid and RK4 switched on exactly the same samples in all 16 matched runs. Gauss feedback was rejected both directly and with a one-sample delay. | [Hybrid results](../../s7_numeric_correctness/hybrid/README.md#results--2026-12-29) · [Reproduction command](../../s7_numeric_correctness/hybrid/README.md#reproduce) · [Manifest](../../s7_numeric_correctness/hybrid/relaxation.json) |
| H01 held-rail replay | On the symmetric RC case at 512 Hz, the same rail trace gave maximum F128 voltage errors of `4.67e-15 V` for Gauss and `2.81e-14 V` for RK4. These errors measure propagation with a fixed rail schedule. | [Reference and error measures](../../s7_numeric_correctness/hybrid/README.md#references-and-error-measures) |

The precision rerun passed 37 targeted CTests and 21 Python research
checks. The hybrid run reproduced its result file byte for byte and passed
four focused CTests.

### Run files on the development host

| Directory | Files |
|---|---|
| `/tmp/s7-precision-recheck.2TzvW6Jo/` | `width/summary.json`, `gauss/summary.json`, `nonlinear/summary.json`, `sweeps/summary.json`, `trapezoid-replay/`, `step-response.csv` and CTest reports |
| `/tmp/s7-step-feedback.Edcatg6t/` | `run/failure.log` for the first delayed Gauss rejection, `run-v3/summary.jsonl` for the measured cases and rail events, `rerun-v3/summary.jsonl` for the fresh rerun, and `regression-ctest.xml` |

Use the reproduction commands above to regenerate the files on another host.

## Earlier results

- [Bundled linear validation](NUMERICAL_VALIDATION_MATRIX.md#linear-response-envelope) covers the ten saved linear diagrams and their headless and Studio traces.
- [Nonlinear comparison report](../../s7_numeric_correctness/REPORT.md) covers pendulum, Duffing, Stuart–Landau and logistic dynamics. It links to the earlier certified comparisons and solver investigations.
- [Numerical limitations register](../../s7_numeric_correctness/KNOWN_NUMERICAL_LIMITATIONS.md) records limits from the earlier experiments. See the 0.3.1 rerun above for the current production F128 measurements.
- [Scientific foundations evidence](SCIENTIFIC_FOUNDATIONS_EVIDENCE.md) covers the separate 0.4.0 compiler entry assessment.

The [hybrid study plan](../../s7_numeric_correctness/HYBRID_SYSTEMS.md)
records the remaining cases. The next planned case is the
[PWM buck converter](../../s7_numeric_correctness/HYBRID_SYSTEMS.md#h02--pwm-buck-converter).
