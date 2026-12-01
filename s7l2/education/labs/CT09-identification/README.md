# CT09 — Which parameters can the data reveal?

**45 minutes · intermediate · prerequisites: [CT01](../CT01-first-order/README.md), [CT03](../CT03-sample-time/README.md), [FN10](../FN10-continuous-discrete/README.md).**
Original identification experiment aligned with MIT 6.3100, Fall 2026, week 2
(readings checked 2026-11-30). Linux, Studio or headless C++; no hardware,
plugin or network. Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs";
method in [Independent verification](#independent-verification));
installed-package and release-candidate checks are open.

**Outcomes.** You will (1) fit a first-order difference equation to recorded
data by least squares, (2) predict from the data alone whether both
parameters are identifiable, and (3) explain why a good-looking fit on poorly
exciting data can still be wrong.

## The plant and the question

A small DC motor: speed ω (rad/s), voltage u (V), time constant τ = 0.5 s and
gain K = 2 rad/s per V, so τ ω′ = −ω + K u. Every input in this lab is constant
between samples, so the exact zero-order-hold (ZOH) model at h = 0.1 s
**is** the sampled physical motor, not an approximation:

```text
y[n+1] = a·y[n] + b·u[n],   a = e^(−h/τ) = 0.8187307530779818,
                            b = K(1 − a)  = 0.36253849384403636
```

(the form `y[n] = λ y[n−1] + γ u[n−1]` of the MIT handout). The graph hides a
and b inside three identical `StateSpace` motors (1×1 matrices,
`design_rate_hz` 10) driven by three different records:

| Record | Input | Start | Excitation |
| --- | --- | --- | --- |
| `motor_prbs` | PRBS7, seed 91, ±1 V, 0.2 s bits (2 samples) | y[0] = 0 | rich: switches often |
| `motor_step` | 0 → 1 V at 0.5 s (n = 5) | y[0] = 0 | one transient |
| `motor_rest` | constant 1 V | y[0] = 2 rad/s, already at rest | none |

The PRBS follows the documented LFSR (x⁷ + x⁶ + 1, MSB first,
[signal sources](../../../docs/SIGNAL_SOURCES.md#prbs-excitation)).
Sample n is observed at Scope time (n+1)h.

## Predict

Least squares chooses (â, b̂) minimizing Σ (y[n+1] − â y[n] − b̂ u[n])² over
n = 0…198. Its normal matrix is ΦᵀΦ with rows Φₙ = (y[n], u[n]).

1. **PRBS:** noise-free data, two independent columns → exact a, b.
2. **Step:** also exact without noise, but most rows repeat (y settled,
   u = 1); the regressor's singular values are 30.59 and 1.545
   (ratio 19.8 against 1.31 for PRBS). With noise it would be far less reliable.
3. **Rest:** y[n] = 2 u[n] at every sample, so the columns are proportional
   (rank 1). Every pair on the line b = 2(1 − a) fits perfectly. Only the DC
   gain b/(1 − a) = 2 rad/s per V is identifiable. The Euler guess
   (â, b̂) = (1 − h/τ, K h/τ) = (0.8, 0.4) lies on this line.

## Run, measure and fit

Open [ct09_identification.s7diagram](ct09_identification.s7diagram), run
**20 s at 10 Hz** (200 samples) and open both Scopes.

1. **Recorded data** (`data_scope`): the three inputs (V) and speeds (rad/s).
2. **Export Full CSV** from that Scope and fit each record with any least-squares
   tool, e.g. `numpy.linalg.lstsq`. Pair y[n+1] with (y[n], u[n]).
3. **One-step prediction** (`model_scope`): the graph's predictor
   `â·y[n] + b̂·u[n]` (Gains `a_hat`, `b_hat`) is delayed one sample and
   subtracted from the PRBS speed. With the Euler guess the residual is
   visibly nonzero. Enter your estimates: select `a_hat`, **F4**, factor
   0.8187307530779818; then `b_hat` 0.36253849384403636. Rerun: the residual
   is zero to rounding from n = 1 on (n = 0 compares y[0] = 0 with the
   Delay's initial 0).

## Independent verification

The [test](../../../s7tests/education_state_space_smoke.cpp) runs the saved graph
through the production loader, validator, compiler and runtime and compares
every output with the [reference](../../../s7tests/education_state_space_reference.hpp):
a, b from the closed-form ZOH, the PRBS from the documented LFSR and the
recurrences above (1e−12 relative). It then fits the **recorded** samples with
its own 2×2 normal equations: PRBS and step recover a, b within 1e−9; the rest
record's normal matrix is singular (condition above 1e12). The scipy/numpy
values the [generator](../../generators/generate_state_space_labs.py) wrote
are in the [design fixture](../../../s7tests/fixtures/education_state_space_design.json).

```bash
cmake --build build --target s7tests_education_state_space
ctest --test-dir build -R '^s7tests_education_state_space$' --output-on-failure -V
```

## Failure experiment

Rewire the predictor to the rest record (`motor_rest` and `hold` instead of
`motor_prbs` and `prbs`). With the wrong Euler guess the residual is
**zero**: a perfect fit to uninformative data is not evidence of a correct
model. Then try any (â, 2(1 − â)).

## Extension

Fit a first-order model to a *second-order* plant (put two motors in
cascade). The PRBS and step records now give different estimates: when the
model structure is wrong, the answer depends on the excitation. Adding sensor
noise (s7noise White Noise) needs repeated seeds and confidence intervals,
not one run.

## Limitations

Noise-free synthetic data; the fit happens outside the graph. The matrices
belong to h = 0.1 s: `design_rate_hz` refuses another run rate.

## Sources

[MIT 6.3100 Fall 2026, “Heat Loss, Parameter Identification, Linearity and Time Invariance”](https://introcontrol.mit.edu/_static/fall26/lectures/Linearity_Parameter_Identification.pdf)
(Sept. 16, 2026; slides 14–18 estimate λ and γ of a first-order difference
equation from step data). Least squares and persistent excitation: titles of
[MIT 6.435 (Spring 2005) lectures 7 and 9](https://ocw.mit.edu/courses/6-435-system-identification-spring-2005/pages/lecture-notes/)
(“Input Design, Persistence of Excitation, Pseudo-random Sequences”; “Least
Squares, Statistical Properties”), content not reproduced;
[numpy.linalg.lstsq](https://numpy.org/doc/stable/reference/generated/numpy.linalg.lstsq.html).
This original S7 experiment illustrates the topic; it reproduces no MIT
problem. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

Next: [CT10](../CT10-state-space-modes/README.md).
[Return to the learning route](../../index.md).
