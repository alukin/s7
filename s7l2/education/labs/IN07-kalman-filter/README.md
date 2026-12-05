# IN07 — How sure is the Kalman filter?

**60 minutes · Prerequisites: [IN06](../IN06-wiener-filter/README.md), [FN09](../FN09-causal-memory/README.md).**

**Your question:** an object drifts at random and a noisy sensor measures its
position ten times per second. A Kalman filter estimates the position *and*
reports how uncertain it is. Is that reported uncertainty true?

## The model

Positions are in metres; one step is 0.1 s. Two seeded white Gaussian
generators (`WhiteNoiseGenerator`, s7noise plugin) drive the graph:

| Signal | Elements | Equation |
| --- | --- | --- |
| Position (random walk) | `process_noise` (σ = 0.125 m, seed 21), `position`, `position_memory` (Delay, 0 m) | x[n] = x[n−1] + w[n], x[−1] = 0, Q = 0.125² = 0.015625 m² |
| Measurement | `sensor_noise` (σ = 0.5 m, seed 22), `measurement` | z[n] = x[n] + v[n], R = 0.5² = 0.25 m² |
| Estimate | `kalman` (`KalmanFilter`, A = H = 1, Q, R as above) | outputs x̂[n] (`estimate`) and P[n] (`variance`) |
| Error | `error`, `error_squared`, `error_meter` | e = x − x̂; a 50-sample (5 s) exponential average of e² |

Because x[−1] = 0 is known exactly, x[0] = w[0] has mean 0 and variance Q:
the filter's prior is `initial_state` [0], `initial_covariance` [[Q]]. The
model is then exactly the one the filter assumes, so it is the optimal
linear estimator from the first sample.

## The filter, step by step

`KalmanFilter` follows Welch and Bishop, Tables 1-1 and 1-2 (see
[STATE_SPACE_ELEMENTS.md](../../../docs/STATE_SPACE_ELEMENTS.md)). At step n,
with the prior x⁻ and P⁻ (P⁻ = Q at n = 0):

    K = P⁻/(P⁻ + R),   x̂ = x⁻ + K (z[n] − x⁻),   P = (1 − K)² P⁻ + K² R,
    then x⁻ ← x̂,   P⁻ ← P + Q.

P does not depend on the measurements. It follows the scalar Riccati
recurrence and converges to the closed form

    P⁻∞ = (Q + √(Q² + 4QR))/2 = 0.070799,   K∞ = P⁻∞/(P⁻∞ + R) = 0.22070,
    P∞ = K∞·R = 0.055174 m².

## Predict, then run

- `variance`: 0.014706 m² at the first sample (QR/(Q + R)), then 0.027049,
  0.036452, … rising to 0.055174 m²; equal to it within 1e−12 from sample 50 (5 s).
- The estimate follows the position with an error of standard deviation
  √0.0552 ≈ 0.23 m; the raw measurement's error has 0.5 m.
- The averaged squared error wanders around 0.055 m². One 5 s average of a
  random signal is not a measurement of P∞ (see *Verification*).

Open [in07_kalman_filter.s7diagram](in07_kalman_filter.s7diagram), run **60 s at 10 Hz** (600 samples) and
open **Position, measurement and estimate (m)** and **Filter variance and
measured squared error (m²)**.

## Change one thing: a worse sensor

Select `sensor_noise`, press F4, set amplitude 0.5 → 1 (true R = 1 m²) and
rerun; leave the filter's R at 0.25. Predict:

- `variance` is **identical** to the first run: P is computed from the model,
  not from the data.
- The actual error grows. With the steady gain K∞ = 0.2207, the error obeys
  e[n] = (1 − K)(e[n−1] + w[n]) − K v[n], so its variance is
  ((1 − K)² Q + K² R_true)/(1 − (1 − K)²) = 0.1482 m², almost three times
  the reported 0.0552.
- Telling the filter the truth (R = [[1]]) gives a new optimum, P∞ = 0.1174 m².

The filter's variance is honest only when its model is. Welch and Bishop
(section 3) make the same point by telling a filter an R 100 times too
large or too small. Undo the edit.

## Verification

`s7tests/education_estimation_smoke.cpp` runs the saved diagram through the
production loader, validator, compiler and runtime:

- **Exact recurrences** (every sample): the random walk and measurement;
  `variance` against the Riccati recurrence and its closed-form limit
  (1e−12); `estimate` against an independent scalar Kalman recursion fed the
  probed measurements (1e−12); the error meter.
- **Library cross-check:** the variance sequence agrees with filterpy's
  `KalmanFilter` (update, then predict; Joseph form) in the fixture written by
  `tools/gen_education_estimation_fixtures.py`.
- **Statistics:** 20 independent seed pairs, 2000 samples each after 50
  samples of burn-in. The mean squared error must contain the theoretical
  value in a 99.99 % Student-t interval (t₀.₉₉₉₉₅,₁₉ = 4.897), for the
  matched filter (0.05517), the mismatched sensor (0.1482) and the corrected
  R (0.1174). A Python simulation (numpy, 20 seeds) gave 0.0555 ± 0.0040,
  0.1488 ± 0.0097 and 0.1161 ± 0.0109 (sample standard deviation per seed).
- Noise values come from `std::normal_distribution` and differ between C++
  standard libraries: only exact recurrences on probed samples and
  multi-seed statistics are compared, never stored noise samples.

```bash
cmake --build build --target s7tests_education_estimation
ctest --test-dir build -R '^s7tests_education_estimation$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## Extension

Track a constant-velocity target instead: state [position, velocity],
A = [[1, 0.1], [0, 1]], H = [[1, 0]]. Build the plant with two Delays, give
`kalman` two estimates and two variances (`output_names`), and predict
which variance settles first.

## Limitations

- A known control input is not part of `KalmanFilter`; see its documentation.
- The filter assumes Gaussian-like second-order statistics and a linear model;
  it reports P, not a guarantee.
- The 5 s meter starts at 0; its first seconds are not steady state.

## Sources

G. Welch and G. Bishop, *An Introduction to the Kalman Filter*, UNC-Chapel
Hill TR 95-041, updated April 5, 2004
([PDF](https://techreports.cs.unc.edu/papers/95-041.pdf)): Tables 1-1 and
1-2, and section 3, "Estimating a Random Constant". The steady-state values
use the scalar Riccati equation derived above, not a value copied from the
report. Course context: [MIT 6.011 (Spring 2018) lecture 9: observers for state estimation](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec9/)
and [lecture 14: LMMSE estimation](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec14/);
MIT 6.3100 (Fall 2026) lists "Optimization of state observers" on its
[calendar](https://introcontrol.mit.edu/fall26/). The 6.011 materials do not
name the Kalman filter; the alignment is topical. Cross-check:
[filterpy `KalmanFilter`](https://filterpy.readthedocs.io/en/latest/kalman/KalmanFilter.html).
This original S7 experiment does not reproduce an MIT problem. Diagram/generator:
CC0-1.0; guide: CC-BY-4.0.

Previous: [IN06](../IN06-wiener-filter/README.md). Next: [IN08](../IN08-time-delay/README.md).
[Return to the learning route](../../index.md).
