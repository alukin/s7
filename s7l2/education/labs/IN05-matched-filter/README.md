# IN05 — Find the pulse in the noise

**60 minutes · Advanced · Prerequisites: [SP05](../SP05-convolution/README.md), [IN02](../IN02-correlation-delay/README.md), [IN04](../IN04-random-lti/README.md).**
Needs the `s7noise` plugin (built with S7 and found by Studio automatically).
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; see [development evidence](../../EVIDENCE.md).

**Your question:** a known pulse may arrive, buried in noise as strong as the
pulse itself. Which filter gives the best yes/no decision, how often will you
be wrong, and what does choosing a threshold trade?

## The model

```text
trigger  1 at n = 0, 32, 64, …  (PulseGenerator 2 Hz, duty 1/32, phase 0)
pulse    p[n] = A·c[n − 32k] for 0 ≤ n − 32k ≤ 4, else 0     (FirFilter, taps A·c)
         c = (+1, +1, +1, −1, +1)  (Barker code of length 5), A = 1 V
received r[n] = p[n] + w[n],  w ~ N(0, σ²), σ = 1 V  (seed 5)
matched  m[n] = Σ_j c[j] r[n−4+j]   (FirFilter, taps = c reversed = (1, −1, 1, 1, 1))
mismatch u[n] = Σ_j c[4−j] r[n−4+j] (FirFilter, taps = c, i.e. not reversed)
decision 1 when m[n] > γ, γ = 2.5 V   (Comparator gt; the same for u)
```

At the end of each pulse, **n = 32k + 4** (hypothesis H1), the matched output
is the sum of the pulse energy and filtered noise:
m ~ N(A·Σc² = **5 V**, σ²·Σc² = **5 V²**). At **n = 32k + 20** (H0) the
filter window holds only noise: m ~ N(0, 5 V²). These windows never overlap,
so every pulse gives one independent H1 trial and one independent H0 trial.
Among all FIR filters of this length, the time-reversed pulse maximizes the
output signal-to-noise ratio in white noise (MIT 6.011 notes, section 14.3.2).

## Predict, then run

With Q(x) the standard normal tail probability, Q(x) = ½ erfc(x/√2):

```text
P_FA = Q(γ/√5),   P_D = Q((γ − 5)/√5),   unreversed filter: P_D = Q((γ − 1)/√5)
```

| γ (V) | P_FA | P_D, matched | P_D, unreversed |
| --- | --- | --- | --- |
| 1.0 | 0.3274 | 0.9632 | 0.5000 |
| **2.5** (saved) | **0.1318** | **0.8682** | **0.2512** |
| 4.0 | 0.0368 | 0.6726 | 0.0899 |
| 5.2 | 0.0100 | 0.4644 | 0.0302 |

The unreversed filter is convolution with the pulse itself: at n = 32k + 4
its output contains A·Σ c[j]c[4−j] = A·1 = **1 V** of signal (its larger
values, 3 V, come two samples early and late), with the same noise. One
forgotten time reversal costs most of the detections.

Open [in05_matched_filter.s7diagram](in05_matched_filter.s7diagram), run **32 s at 64 Hz** (64 pulses)
and open **Detection**. Zoom on one period: `pulse` shows the ±1 V chips,
`received` hides them, `matched` rises to about 5 V at t = (32k + 5)/64 s.
Count the decisions at n = 32k + 4 and 32k + 20 over the run: with only 64
trials each, your P_D estimate has a standard deviation of about
√(0.87·0.13/64) ≈ 0.04. Pool seeds (F4 on `noise`) for better numbers.

## The ROC

F4 on `threshold`: γ = 2.5 → **5.2 V**, rerun, and measure the new
(P_FA, P_D). Lowering γ buys detections with false alarms; the measured
points fall on the curve P_D = Q(Q⁻¹(P_FA) − √5), the receiver operating
characteristic for a detection index d = A√5/σ = 2.24. The equal-error
threshold γ = 2.5 V = half the signal gives P_FA = 1 − P_D. A Neyman-Pearson
design fixes P_FA (say 0.01, γ = 5.2 V) and accepts the resulting P_D.

## Independent verification

The [headless test](../../../s7tests/education_stochastic_smoke.cpp) runs the
saved graph with the production runtime and `s7noise`:

- **Exact (every run):** the pulse train (Barker-5 every 32 samples), r = p
  + w, both filter outputs against direct sums of the recorded `received`
  (1e−12), and every decision against the recorded filter output and γ.
- **Rates, 40 seeds × 64 pulses = 2560 H1 and 2560 H0 trials per
  threshold**, for γ = 2.5 (saved), 1, 4 and 5.2 V (the `threshold` value
  changed in the saved graph): matched P_FA and P_D, unreversed P_FA and
  P_D, each with the Q-function value inside its 99.99 % Wilson interval
  ([NIST/SEMATECH e-Handbook 7.2.4.1](https://www.itl.nist.gov/div898/handbook/prc/section2/prc241.htm)).
  The four measured (P_FA, P_D) points are printed as the ROC.

```bash
cmake --build build --target s7tests_education_stochastic
ctest --test-dir build -R '^s7tests_education_stochastic$' --output-on-failure -V
```

## Extension

Replace the Barker code by a rectangular pulse c = (1, 1, 1, 1, 1) in both
`pulse` and `matched` (a symmetric pulse is its own reversal). Predict
P_D at γ = 2.5 V: unchanged, because only Σc² matters in white noise. What
changes is how sharply the matched output peaks in time — compare the two
autocorrelations (Barker: 5 with sidelobes 0 or 1).

## Limitations

The detector decides only at the known instants n = 32k + 4; finding an
unknown arrival time needs a search over the whole output (and its own false
alarm count). Studio's `decision` channel is 1 at every sample above γ,
including samples near, but not at, the decision instants. The noise is
white and Gaussian with known σ; coloured noise needs a whitening or
generalized matched filter (MIT 6.011 notes, section 14.3.4).

## Sources

[MIT 6.011 (Spring 2018) lecture 24: Matched filtering](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec24/)
and [lecture 23: Neyman-Pearson testing; signal detection](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec23/);
Oppenheim and Verghese course notes,
[chapter 13, Hypothesis testing](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap13/)
(section 13.2.5, Neyman-Pearson detection and receiver operating
characteristics) and [chapter 14, Signal detection](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap14/)
(sections 14.2.1 matched filtering, 14.3.1 pulse detection in white noise,
14.3.2 maximizing SNR). Barker code: [Barker code](https://en.wikipedia.org/wiki/Barker_code);
Q-function: [Q-function](https://en.wikipedia.org/wiki/Q-function). This
original S7 experiment illustrates the topic; it reproduces no MIT problem.
Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [IN04](../IN04-random-lti/README.md).
[Return to the learning route](../../index.md).
