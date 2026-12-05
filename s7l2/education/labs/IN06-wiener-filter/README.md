# IN06 — How much noise can a filter remove?

**60 minutes · Prerequisites: [FN09](../FN09-causal-memory/README.md), [SP06](../SP06-three-tap-fir/README.md);
random variables, mean and variance.**

**Your question:** a sensor adds as much noise as there is signal. You know
only the *statistics* of the signal and the noise, never the signal itself.
What is the best fixed filter, and how good can it be?

## The model

All signals are in volts; one step is 10 ms (the period does not enter the
statistics). Two seeded white Gaussian generators (`WhiteNoiseGenerator`,
s7noise plugin) drive the graph:

| Signal | Elements | Equation |
| --- | --- | --- |
| Clean signal | `drive` (σ = 0.75 V, seed 11), `signal`, `signal_memory` (Delay, 0 V) | s[n] = 0.8 s[n−1] + w[n], s[−1] = 0 |
| Observation | `sensor_noise` (σ = 1 V, seed 12), `observed` | x[n] = s[n] + v[n] |
| Estimate | `wiener` (`FirFilter`, 8 taps, zero history) | ŝ[n] = Σₖ h[k] x[n−k], k = 0…7 |
| Error | `error` | e[n] = s[n] − ŝ[n] |

The signal is a first-order autoregressive (AR(1)) process. Once its start
from rest has died away (0.64ⁿ, negligible after 50 samples) it is wide-sense
stationary with

- variance σₛ² = 0.75²/(1 − 0.8²) = 1.5625 V²,
- autocorrelation R_s(k) = 1.5625·0.8^|k| V²,
- and, because v is independent of s, R_x(k) = R_s(k) + δ[k]·1 V² and
  R_sx(k) = E[s[n] x[n−k]] = R_s(k).

Two meters (`IirFilter` with b0 = 0.002, a1 = −0.998, an exponential average
with a 500-sample, 5 s time constant) show the running mean-square error of
the raw observation, (x − s)² = v², and of the Wiener estimate, e².

## Design: the Wiener–Hopf normal equations

The filter that minimises E[e²] among all 8-tap causal FIR filters makes the
error orthogonal to every input sample it uses:
E[e[n] x[n−k]] = 0 for k = 0…7. Written out, this is a Toeplitz linear system

    Σⱼ h[j] R_x(k − j) = R_sx(k),   k = 0…7,

and the minimum error is J_min = σₛ² − Σₖ h[k] R_sx(k). The generator
`education/generators/generate_estimation_image_labs.py` solves this system
once, **offline**, and writes the taps into `wiener`:

| k | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| h[k] | 0.46180 | 0.19883 | 0.08561 | 0.03687 | 0.01589 | 0.00689 | 0.00307 | 0.00157 |

## Predict, then run

Before running, predict these mean-square errors (V²):

| Estimator | MSE |
| --- | --- |
| Use the observation itself, ŝ = x | σᵥ² = 1 |
| 8-tap moving average, h[k] = 1/8 | 1.0071 — *worse* than doing nothing: it blurs the signal |
| 8-tap Wiener filter (this graph) | J_min = 0.46180 = σᵥ²·h[0] (row k = 0 of the normal equations) |
| Any longer causal filter (limit) | 0.46180 — 8 taps already reach the causal optimum to 1e−6 |
| Non-causal smoother (uses future samples) | 0.37163 — the price of causality |

Open [in06_wiener_filter.s7diagram](in06_wiener_filter.s7diagram) and run **40 s at 100 Hz** (4000
samples). Open **Signal, observation and estimate (V)** and
**Mean-square error (V²)**. The meters start at 0 and settle after about
15 s: `raw_mse` near 1 V², `wiener_mse` near 0.46 V². A single 5 s average of
a random signal fluctuates by several hundredths; one run is an
illustration, not a measurement of J_min (see *Verification*).

## Change one thing: the noise doubles

Select `sensor_noise`, press F4, set amplitude 1 → 2 and rerun. The taps were
designed for σᵥ = 1. Predict, with J(h) = σₛ² − 2 hᵀr + hᵀR_x h:

- raw observation: 4 V²;
- the saved (now mismatched) taps: 1.2472 V²;
- taps redesigned for σᵥ = 2 (h[0] = 0.2195): 0.8778 V².

A Wiener filter is optimal only for the statistics it was designed with.
Undo the edit.

## Verification

`s7tests/education_estimation_smoke.cpp` runs the saved diagram through the
production loader, validator, compiler and runtime:

- **Exact graph recurrences** (every sample, 1e−12): s[n] = w[n] + 0.8 s[n−1],
  x = s + v, ŝ = Σ h[k] x[n−k] from the probed observation, both meters.
- **Design:** the saved taps equal an independent Gaussian-elimination
  solution of the normal equations in
  `s7tests/education_estimation_reference.hpp` (1e−12), and both agree with
  `scipy.linalg.solve_toeplitz` (Levinson–Durbin) in the library fixture.
- **Statistics:** 20 independent seed pairs, 20 000 samples each after a
  200-sample burn-in. The mean MSE must contain the theoretical value in a
  99.99 % Student-t interval (t₀.₉₉₉₉₅,₁₉ = 4.897); the same for the
  orthogonality E[e[n] x[n−k]] = 0, k = 0…7, and for the mismatched
  (σᵥ = 2, 1.2472) and redesigned (0.8778) cases. A Python simulation of
  this design (numpy, 20 seeds) gave 0.4612 ± 0.0044 (sample standard
  deviation per seed) against 0.46180.
- **Why statistics only:** the noise comes from `std::normal_distribution`,
  whose values differ between C++ standard libraries. Sample values are never
  compared with stored numbers; only exact recurrences on the probed samples
  and multi-seed statistics are. With fixed seeds the result is reproducible
  on one standard library; on another, each interval check has a 10⁻⁴ chance
  of a false failure.

```bash
cmake --build build --target s7tests_education_estimation
ctest --test-dir build -R '^s7tests_education_estimation$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## Extension

Estimate s[n − 3] instead of s[n] (a *smoother* with three samples of
delay): the right-hand side becomes R_s(k − 3). Solve the 8×8 system for
it, enter the taps, add a 3-sample delay to `signal` before `error`, and
compare the MSE with 0.4618 and the non-causal limit 0.3716.

## Limitations

- The design uses the *true* model statistics; a real Wiener filter must
  estimate them, and estimation error adds to the MSE.
- The meters average over 5 s; their start-up (they begin at 0) and the
  filter's first 7 samples (zero history) are not steady state.
- Gaussian noise values are not portable across C++ standard libraries.

## Sources

[MIT 6.011 (Spring 2018) lecture 20: Wiener filtering](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec20/),
[lecture 21: Wiener filtering illustrations](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec21/)
and [lecture 15: normal equations](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec15/).
The [6.011 readings](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/pages/readings/)
assign A. V. Oppenheim and G. C. Verghese, *Signals, Systems and Inference*
(Pearson, 2015), sections 12.1–12.4, for Wiener filtering. Normal equations
solved with [`scipy.linalg.solve_toeplitz`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.linalg.solve_toeplitz.html)
for the cross-check. This original S7 experiment illustrates the topic; it
does not reproduce an MIT problem or a textbook example. Diagram/generator:
CC0-1.0; guide: CC-BY-4.0.

Next: [IN07](../IN07-kalman-filter/README.md). [Return to the learning route](../../index.md).
