# IN01 — One run or many runs?

**45 minutes · Intermediate · Prerequisite: [SP15](../SP15-noise-correlation/README.md).**
Needs the `s7noise` plugin (built with S7 and found by Studio automatically).
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; see [development evidence](../../EVIDENCE.md).

**Your question:** a random process is a whole collection (an *ensemble*) of
possible signals. You can only ever run one at a time. What can one run tell
you, what needs many runs, and how many is enough?

## The model

White Gaussian noise w[n] ~ N(0, σ²), σ = 1 V, independent from step to step
(`noise`, seed 101). From it the graph builds, with `count` = n+1:

| Channel | Element | Definition | Ensemble mean | Ensemble variance |
| --- | --- | --- | --- | --- |
| `walk` | `Accumulator` | S[n] = w[0] + … + w[n] (random walk) | 0 | (n+1)σ² |
| `time average` | `Divider` | S[n]/(n+1) | 0 | σ²/(n+1) |
| `normalized walk` | `MathFunction` √ and `Divider` | S[n]/√(n+1) | 0 | σ² |

The walk is **not stationary**: its spread grows with n. The time average of
the stationary noise converges to the ensemble mean 0 — the noise is
*mean-ergodic* — at the rate 1/√(n+1). The normalized walk has the same
distribution N(0, σ²) at every n, although one realization of it wanders
slowly (its neighbouring values are strongly correlated).

## Predict, then run

Open [in01_ensemble_statistics.s7diagram](in01_ensemble_statistics.s7diagram) and run **4 s at 64 Hz**
(n = 0…255; sample n is shown at t = (n+1)/64 s). Before you look, write
down for t = 4 s (n = 255):

- `walk`: one draw from N(0, 256 V²): 95 % of seeds within ±1.96·16 = **±31.4 V**;
- `time average`: within **±0.1225 V** (1.96/16) for 95 % of seeds;
- `normalized walk`: within **±1.96 V** for 95 % of seeds.

One run gives **one number** for each. It cannot show you the ±31.4 V spread;
that is a statement about many runs.

## Build an ensemble by hand

Select `noise`, press **F4**, set **seed 101 → 102**, run, and note `walk` and
`time average` at 4 s. Repeat for seeds 103…110 (or share results across the
class). With ten values, estimate the ensemble mean and standard deviation of
S[255]. The standard error of a ten-run mean is 16/√10 ≈ 5 V, so a class
average of a few volts away from zero is expected, not a failure. Is your
standard deviation near 16 V? (With ten samples, a 95 % interval for σ is
about 0.69 s to 1.83 s, NIST/SEMATECH e-Handbook §1.3.5.8.)

Then set **seed 0** and run twice: the records differ. Seed 0 asks the
operating system for a fresh seed, so the run cannot be reproduced.

## Independent verification

The [headless test](../../../s7tests/education_stochastic_smoke.cpp) runs the
saved graph with the production loader, validator, compiler and runtime:

- **Exact (every run):** `walk`, `time average` and `normalized walk` against
  sums of the recorded noise (1e−12); seed 101 twice gives identical records;
  seed 0 twice gives different records.
- **Ensemble, 400 seeds (1–400):** z = S[63]/8 and z = S[255]/16 are N(0, 1):
  their average within ±3.89/√400 and Σz² inside the chi-square(400) 99.99 %
  interval [299.25, 519.58]. The number of seeds with |time average| <
  1.96/16 must have 0.95 inside its 99.99 % Wilson interval
  ([NIST/SEMATECH e-Handbook 7.2.4.1](https://www.itl.nist.gov/div898/handbook/prc/section2/prc241.htm)).
- **Seeds as independent runs:** the 200 disjoint pairs of seeds (1, 2),
  (3, 4), … have normalized correlations Σ w_a[n] w_b[n]/16 that pass the
  same z/chi-square(200) check. Treating differently seeded mt19937 streams
  as independent is an assumption; this only tests it indirectly.

```bash
cmake --build build --target s7tests_education_stochastic
ctest --test-dir build -R '^s7tests_education_stochastic$' --output-on-failure -V
```

The fixed seeds make the test deterministic on one build. On a standard
library that draws other numbers, each interval still holds with
probability 0.9999 per check.

## Failure to recognize

Sample variance from **one** run of the walk (the variance of S[0..255] over
time) is not (n+1)σ²: the walk is not stationary, so a time average does not
estimate the ensemble variance. Compute it for your run (Scope → export, or
estimate by eye) and compare with 256 V².

## Extension

Replace the noise with `PRBSGenerator` (±1 V, bit time 1/64 s). The walk of
a PRBS is deterministic: predict S[126] (one period, sum 1 V). Which of the
three channels still behaves "randomly", and what does a seed mean for it?

## Limitations

Pseudo-random noise (mt19937 with `std::normal_distribution`) is repeatable
on one build only. Hand-built ensembles of a few runs give wide intervals;
the automated test uses 400 runs. The `count` is an F64 accumulator and is
exact far beyond any practical run length.

## Sources

[MIT 6.011 (Spring 2018) lecture 15: Normal equations; random processes](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec15/);
Oppenheim and Verghese course notes,
[chapter 9, Random processes](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap09/),
sections 9.1 (definition and examples), 9.3 (wide-sense stationarity) and 9.6
(ergodicity). Confidence intervals: [NIST/SEMATECH e-Handbook 1.3.5.8, chi-square test for the variance](https://www.itl.nist.gov/div898/handbook/eda/section3/eda358.htm).
This original S7 experiment illustrates the topic; it reproduces no MIT
problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [SP15](../SP15-noise-correlation/README.md). Next: [IN02 — how late is the echo?](../IN02-correlation-delay/README.md)
[Return to the learning route](../../index.md).
