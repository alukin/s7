# IN04 — Identify a filter with noise

**60 minutes · Advanced · Prerequisites: [SP06](../SP06-three-tap-fir/README.md), [IN02](../IN02-correlation-delay/README.md), [IN03](../IN03-power-spectral-density/README.md).**
Needs the `s7noise` plugin (built with S7 and found by Studio automatically).
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; see [development evidence](../../EVIDENCE.md).

**Your question:** you may not apply an impulse to a system, only feed it
noise and record what comes out. Can the noise reveal the impulse response,
the output power and the output spectrum?

## The model

White input w[n] ~ N(0, σ²), σ = 1 V (`noise`, seed 4), through the FIR
`system` with h = [1, 0.5, −0.25] (taps[k] multiplies w[n−k]; history 0):

```text
y[n] = w[n] + 0.5 w[n−1] − 0.25 w[n−2]
```

For a wide-sense stationary white input (MIT 6.011 notes, sections 9.8 and
10.2.1):

| Quantity | Formula | Value |
| --- | --- | --- |
| output variance | σ² Σ h[k]² | **1.3125 V²** |
| output autocorrelation | R_yy[m] = σ² Σ h[k] h[k+m] | 1.3125, 0.375, −0.25 V² at m = 0, 1, 2 |
| input–output cross-correlation | R_yw[k] = E[y[n] w[n−k]] = σ² h[k] | **1, 0.5, −0.25 V²** |
| output PSD | S_yy(f) = \|H(f)\|² S_ww(f), one-sided 2σ²\|H\|²/Fs | \|H\|² = 1.5625 at 0 Hz, 0.0625 at 32 Hz |

The graph measures the running mean square of y (`output power`) and three
running cross-products ĥ[k] = (1/(n+1)) Σ y[n]·w[n−k] (`h0`, `h1`, `h2`, with
two explicit Delay elements for w[n−1] and w[n−2]). These are estimates of
σ²h[k], so with σ = 1 V they estimate h itself — **system identification by
cross-correlation**.

## Predict, then run

Open [in04_random_lti.s7diagram](in04_random_lti.s7diagram) and run **16 s at 64 Hz** (N = 1024).
At the end, the exact expectations include the start-up (the delayed copies
begin at 0 V): ĥ0 = 1, ĥ1 = 0.5·1023/1024 = 0.49951, ĥ2 = −0.25·1022/1024 =
−0.24951 V², output power 1.31213 V². Their exact standard deviations (from
Isserlis' theorem for Gaussian inputs) are 0.048, 0.032, 0.037 and 0.064 V²:
your one run lands within about ±0.1 V² of the truth (95 %).

Then analyze `output` in the Scope: Spectrum, N = 64, **Rectangular**, PSD,
and step through 1-second intervals — or analyze 0–16 s with N = 1024. The
shape follows |H|²·0.03125 V²/Hz: 0.049 V²/Hz near DC, 0.002 V²/Hz near
32 Hz, a factor 25. Analyze `input` the same way: flat 0.03125 V²/Hz.

## Change one thing

F4 on `noise`: amplitude 1 → **2 V**. Predict: output power 5.25 V² and
ĥ = 4, 2, −1 V². The cross-correlation measures σ²h, not h: identification
needs the input variance. (With the GNU standard library the σ = 2 V draws
are exactly twice the σ = 1 V draws for the same seed, so every estimate is
exactly ×4; the C++ standard does not promise that.)

## Failure experiment

Feed the system a **coloured** input: insert a `FirFilter` with taps
[1, 1] after `noise`, feeding both `system` and `w1` (so u[n] = w[n] + w[n−1]
is the input everywhere). Now R_uu = 2, 1 at lags 0, ±1 and the estimates
converge to R_yu[k] = Σ_j h[j] R_uu[k−j] = **2.5, 1.75, 0 V²**, not h.
Cross-correlation identifies h only when the input is white (or after
dividing out the input's correlation).

## Independent verification

The [headless test](../../../s7tests/education_stochastic_smoke.cpp) runs the
saved graph with the production runtime and `s7noise`:

- **Exact (every run):** y against a direct convolution of the recorded
  input, `output power` and ĥ[k] against sums of recorded products (1e−12).
- **50 seeds (1–50):** each of ĥ0, ĥ1, ĥ2 and the output power at n = 1023
  is standardized by its exact finite-N mean and variance (zero input
  history included) and must pass the z/chi-square(50) 99.99 % check.
- **Output PSD:** the rectangular periodograms of 64-sample output segments
  1–15 (segment 0 holds the start-up), 750 per bin, averaged and divided by
  the exact expected periodogram Σ(N−|d|)R_yy[d]e^{−jωd} (the Fejér-smoothed
  |H|²σ²); every bin k = 1…31 must lie within 4.5 standard errors of 1, the
  standard error using Var|X|² = (E|X|²)² + |E X²|². Neighbouring segments
  share two samples of filter memory and are treated as independent; this
  is an approximation.
- **σ = 2 V:** relations exact; if this standard library draws exactly 2×,
  every estimate must be exactly 4×.

```bash
cmake --build build --target s7tests_education_stochastic
ctest --test-dir build -R '^s7tests_education_stochastic$' --output-on-failure -V
```

## Limitations

The estimates divide by n+1, so ĥ1 and ĥ2 carry a start-up bias of order
k/N; it is part of the reference, not a tolerance. Finite records give
±0.1 V² single-run scatter; halving it needs four times the run length.
The FIR has no `design_rate_hz`; its taps are per-sample coefficients.

## Sources

[MIT 6.011 (Spring 2018) lecture 17: LTI filtering of WSS processes](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec17/);
Oppenheim and Verghese course notes,
[chapter 9](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap09/)
section 9.8 (the effect of LTI systems on WSS processes) and
[chapter 10](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap10/)
section 10.2.1 (system identification using random processes as input).
PSD normalization: [`scipy.signal.periodogram`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.periodogram.html).
This original S7 experiment illustrates the topic; it reproduces no MIT
problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [IN03](../IN03-power-spectral-density/README.md). Next: [IN05 — find the pulse in the noise](../IN05-matched-filter/README.md)
[Return to the learning route](../../index.md).
