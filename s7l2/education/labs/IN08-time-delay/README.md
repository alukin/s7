# IN08 — Which microphone heard it first?

**60 minutes · Prerequisites: [IN06](../IN06-wiener-filter/README.md), [SP05](../SP05-convolution/README.md);
correlation of two signals.**

**Your question:** one broadband source, two microphones at different
distances. Cross-correlating the two recordings should reveal the time
difference of arrival (TDOA). When does it work, and what must be true about
the clocks?

## What this lab is, and is not

This is a **synthetic, single-node** experiment. Both "microphones" are
signals in one graph, sampled by one model clock at 8 kHz; the propagation
delays are **put in explicitly** as whole-sample delay lines. Nothing here
measures a network, and no claim is made that two real sensors share a
clock. In a distributed system the sample index of each sensor must be tied
to a common time base by an explicit, measured synchronization; the order or
time at which packets arrive does **not** establish that sampling was
synchronized. The *clock offset* experiment below shows what an unknown
offset does to the answer.

## The model

One sample is 125 µs; sound travels c·h = 343/8000 = 0.042875 m per sample.

| Signal | Elements | Equation |
| --- | --- | --- |
| Source | `source` (`PRBSGenerator`, order 15, seed 1, ±1, one bit per sample) | p[n], deterministic and broadband |
| Path to A | `path_a` (`FirFilter`, 21 taps, only h[20] = 1) | p[n − 20]: 0.8575 m |
| Path to B | `path_b` (`FirFilter`, 28 taps, only h[27] = 1) | p[n − 27]: 1.157625 m |
| Microphones | `noise_a`, `noise_b` (σ = 1, seeds 31, 32), `mic_a`, `mic_b` | a[n] = p[n − 20] + ν_a[n], b[n] = p[n − 27] + ν_b[n] (0 dB SNR) |
| Correlation | `xcorr` (`CrossCorrelation`, window 256, max_lag 16, hop 32, coeff) | R(m) = Σₙ b[n+m] a[n] over the latest 256 samples, normalised by √(Σb²·Σa²) |
| Peak | `peak` (`ArgMax`, index_offset −16) | lag = argmax R(m), m = −16…16; `value` = R at the peak |
| Distance | `path_difference` (Gain 0.042875) | c·lag·h, in metres |

`xcorr` follows MATLAB's `xcorr(x, y)` lag convention: with x = B (input 0)
and y = A (input 1), a **positive** lag means B is delayed relative to A.
It computes at the sample that fills the window (the 256th) and then every
32 samples, holding its result in between; `valid` is 0 before that, and the
lag reads −16 (the index of the first of 33 equal zeros).

## Predict, then run

- True TDOA: 27 − 20 = **7 samples** = 0.875 ms; path difference
  7·0.042875 = **0.300125 m**. Two microphones fix only this difference: the
  source lies on one branch of a hyperbola, not at a point.
- With unit-power signal and noise at each microphone, the expected peak
  coefficient is 1/√((1+1)(1+1)) = **0.5**; a Python simulation of this graph
  (numpy noise) gave 0.487 ± 0.042 over windows.
- At 0 dB every window should find lag 7 (200 simulated seed pairs × 55
  windows: no miss).

Open [in08_time_delay.s7diagram](in08_time_delay.s7diagram), run **0.25 s at 8000 Hz** (2000 samples,
55 correlation windows) and open **Microphones A and B (V)** and
**Delay estimate**.

## Change one thing: bury microphone B

Select `noise_b`, press F4, set amplitude 1 → 8 (−18 dB) and rerun. The peak
coefficient drops to about 1/√(2·65) ≈ 0.09, comparable to the spread of the
other 32 lags. Predict that lag 7 appears in only about a quarter of the
windows (simulated with numpy noise: 25.6 % on average over 400 seed pairs,
with a spread of ±12.8 % between seed pairs). The estimator never
reports "I don't know"; only the low peak coefficient warns you. Undo the edit.

## Failure experiments

1. **Unknown clock offset.** Replace `path_b` taps by a one at index 29
   (`[0, …, 0, 1]`, 30 taps): microphone B's samples are labelled two
   samples late, as if its clock were offset by 250 µs. Every window now
   reports lag 9 and a path difference of 0.385875 m — wrong by 0.08575 m,
   and indistinguishable from a different geometry. Correlation can measure
   only what the timestamps say.
2. **Search range too short.** Set `xcorr` max_lag 4 and `peak` length 9,
   index_offset −4. The true lag is outside the search: the estimate
   scatters over −4…4, never 7, and nothing in the output says so.

## Verification

`s7tests/education_estimation_smoke.cpp` loads the s7spectral plugin
(`CrossCorrelation`, `ArgMax`) and runs the saved diagram:

- **Exact graph relations** (every sample): each microphone equals the probed
  source delayed by its path plus its probed noise; `valid`; the lag and peak
  value equal an independent direct evaluation of the coefficient-normalised
  cross-correlation of the probed microphone signals at the update instants
  (1e−12; a near-tie within 1e−12 between two lags is accepted either way);
  `path_difference` = 0.042875·lag.
- **Statistics:** 20 seed pairs at 0 dB — every window gives 7; 20 seed pairs
  with `noise_b` amplitude 8 — the mean correct-lag fraction must contain the
  numpy Monte Carlo value 0.256 (400 seed pairs, in the library fixture) within a 99.99 %
  Student-t interval plus four Monte Carlo standard errors.
- **Failure cases:** the clock-offset edit gives lag 9 in every window; the
  short search range never gives 7.

The test needs the out-of-tree s7spectral plugin and is skipped (exit 77)
when it is not built.

```bash
ctest --test-dir build -R '^s7tests_education_estimation_spectral$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## Extension

Add a third microphone C at 23 samples and a second `CrossCorrelation`
(C against A). Two path differences now give two hyperbolas; sketch where
they meet. Which TDOA error matters more when the microphones are close
together?

## Limitations

- Whole-sample delays only: a real delay between samples needs interpolation
  of the correlation peak (and the estimate here is quantised to 42.9 mm).
- One model clock: sensor clock drift, jitter and synchronization error are
  emulated only by the explicit offset experiment.
- Gaussian noise values are not portable across C++ standard libraries;
  claims about noise are tested only as multi-seed statistics.

## Sources

Lag and scaling convention: [MATLAB `xcorr`](https://www.mathworks.com/help/signal/ref/xcorr.html)
and [`scipy.signal.correlation_lags`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.correlation_lags.html).
Course context: [MIT 6.011 (Spring 2018) lecture 16: wide-sense stationary processes](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec16/)
and [lecture 24: matched filtering](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec24/).
TDOA across sensors extends S7's distributed-engineering interests and is
**not** attributed to an MIT exercise. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [IN07](../IN07-kalman-filter/README.md). [Return to the learning route](../../index.md).
