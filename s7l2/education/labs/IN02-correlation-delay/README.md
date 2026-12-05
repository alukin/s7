# IN02 — How late is the echo?

**50 minutes · Intermediate · Prerequisites: [SP15](../SP15-noise-correlation/README.md), [IN01](../IN01-ensemble-statistics/README.md).**
Needs the `s7noise` plugin and the optional **`s7spectral` analysis plugin**
(`CrossCorrelation`, `ArgMax`). Studio reports the missing plugin if your
installation does not include the analysis plugins.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; see [development evidence](../../EVIDENCE.md).

**Your question:** a receiver hears the transmitted noise 7 samples late,
buried in its own interference. Correlation finds the delay — but only if you
know which way the lag axis points.

## The model

```text
source       s[n] ~ N(0, 1 V²)            (seed 2)
interference v[n] ~ N(0, 0.25 V²)         (seed 22, independent)
received     r[n] = s[n−7] + v[n]         (seven explicit Delay elements, initial 0 V)
echo         e[n] = s[n] + 0.5 s[n−7]
```

`xcorr` (`CrossCorrelation`, window 256, max_lag 16, hop 1, scaling
biased) computes, over the latest 256 samples (oldest first, index 0…255),

```text
R_rs(m) = (1/256) Σ_n r[n+m] s[n],   m = −16 … 16
```

with MATLAB `xcorr(r, s, 16, 'biased')` conventions: output index i is lag
i − 16, and a **positive lag means the first input (x = r) is later** than
the second (y = s). `peak` (`ArgMax`, index_offset −16) reports the lag of
the largest value and that value. `valid` becomes 1 when the window is full.

## Predict, then run

Expected values: E[r[n+m] s[n]] = σ²δ(m−7), so R_rs peaks at **m = +7** with
mean (256−7)/256·1 V² = **0.9727 V²** (biased: only 249 products in the
window), standard deviation √(249·2.25)/256 = 0.029 V². All other lags have
mean 0 and standard deviation about 0.07 V², so a wrong answer is
essentially impossible at this signal-to-interference ratio.

Open [in02_correlation_delay.s7diagram](in02_correlation_delay.s7diagram) and run **8 s at 64 Hz**. Open
**Correlation and delay**:

- until t = 4 s, `valid` = 0, the correlation array is all zeros and `lag`
  reads −16 (the first of equal values, index 0). Never read a
  measurement before it is valid;
- from t = 4 s (n = 255) on, `lag` = **+7 samples = 109.4 ms** and
  `peak value` ≈ 0.97 V².

## Two conventions, one answer

In the Scope, open **Correlation**, choose **A = source**, **B = received**,
N = 256, maximum |lag| 16, **Biased**. Studio defines
r_AB[l] = Σ A[n]·B[n+l], *positive lag = B later than A*
([pair analysis](../../../docs/STUDIO_PAIR_ANALYSIS.md)). Its peak is also
**+7**, because Studio's (A, B) = (s, r) plays the role of xcorr's (y, x).
Swap A and B: the peak moves to −7. Write both conventions next to each
other before you trust any sign.

Now autocorrelation: choose **Auto-correlation** of `echo`. Predict peaks at
lag 0 (1 + 0.25 = 1.25 V²) and **±7** (0.5·249/256 ≈ 0.49 V²), zero
elsewhere. The autocorrelation of an echo reveals the echo delay without the
original — but not its sign: autocorrelation is always even.

## Failure experiments

1. **Search range too small.** F4 on `xcorr`: max_lag 16 → **4**; F4 on
   `peak`: length 33 → **9** and index_offset −16 → **−4** (the array length
   must match 2·max_lag+1, otherwise validation refuses the graph). Rerun.
   `lag` now reports some value in −4…4 with a peak value below 0.5 V²: a
   noise peak. An argmax always returns *something*; only the peak value
   (compare 0.97 with the 0.07 V² noise level) tells you it is meaningless.
2. **Inputs exchanged.** Connect `source` to x and `received` to y: the lag
   is −7. Same data, opposite sign.
3. **Louder interference.** F4 on `interference`: amplitude 0.5 → 2 V. The
   peak mean stays 0.97 V², but the noise lags now have standard deviation
   √((1+4)/256) ≈ 0.14 V². How short a window could you still trust?

## Independent verification

The [headless test](../../../s7tests/education_stochastic_smoke.cpp) runs the
saved graph with the production runtime, `s7noise` and the `s7spectral`
plugin built by the `s7spectral_sdk_smoke` test (otherwise it is skipped):

- **Exact (every run):** r = s[n−7] + v and e = s + 0.5 s[n−7] (1e−12);
  `valid` from n = 255; before that lag −16 and peak 0; from then on, at every
  step, `peak value` equals the largest **direct** biased correlation of the
  recorded r and s over lags −16…16 and the reported lag holds that value
  (1e−12).
- **40 seed pairs (s: 1–40, v: 1001–1040):** lag = +7 at every valid step;
  z = (peak − 0.97266)/0.02931 at t = 8 s passes the z/chi-square(40) 99.99 %
  check; the echo's biased R(0), R(3), R(7) over the last 256 samples match
  1.25, 0 and 0.4863 V² using exact Gaussian variances (Isserlis' theorem).
- **Failures:** exchanged inputs give −7; with max_lag 4 the lag stays in
  ±4 and the peak below 0.5 V² for all 40 seed pairs.

```bash
ctest --test-dir build -R '^(s7spectral_sdk_smoke|s7tests_education_stochastic_xcorr)$' --output-on-failure -V
```

## Limitations

`CrossCorrelation`'s window and lags are counted in samples, not seconds.
It recomputes all lags every step (O(window·lags)); for long windows use a
larger hop. The plugin is optional and out-of-tree; without it Studio's
Correlation tab still measures the same lags from the recording, but the
lag is then not part of the causal graph.

## Sources

[MIT 6.011 (Spring 2018) lecture 16: Wide-sense stationary processes; LTI filtering of WSS processes](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec16/);
Oppenheim and Verghese course notes,
[chapter 9, Random processes](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap09/),
section 9.3 (correlation and covariance functions). Lag and scaling
definitions: [MATLAB `xcorr`](https://www.mathworks.com/help/signal/ref/xcorr.html).
This original S7 experiment illustrates the topic; it reproduces no MIT
problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [IN01](../IN01-ensemble-statistics/README.md). Next: [IN03 — where does the power live?](../IN03-power-spectral-density/README.md)
[Return to the learning route](../../index.md).
