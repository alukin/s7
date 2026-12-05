# SP15 — Random, or only random-looking?

**45 minutes · Intermediate · Prerequisites: [SP06](../SP06-three-tap-fir/README.md), [SP09](../SP09-window-normalization/README.md).**
Needs the `s7noise` plugin (built with S7 and found by Studio automatically).
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; see [development evidence](../../EVIDENCE.md).

**Your question:** a ±1 V pseudo-random binary sequence and seeded Gaussian
noise both look like noise on the Scope. Which one is random, and how would
you tell from measurements alone?

## The two sources

| Signal | Element | Definition |
| --- | --- | --- |
| `prbs` | `PRBSGenerator`, order 7, seed 1, bit time 1/64 s, ±1 V | PRBS7, polynomial x⁷ + x⁶ + 1: bits a[0..6] are the seed's bits 6…0 (0000001), then a[n] = a[n−7] XOR a[n−6]; bit 1 → +1 V, bit 0 → −1 V |
| `noise` | `WhiteNoiseGenerator`, σ = 1 V, seed 15 | an independent N(0, 1 V²) draw per step |

Both have mean square 1 V². The PRBS is a deterministic **maximal-length
sequence**: it repeats every 127 samples, and every period has 64 highs and
63 lows. The noise never repeats; with a nonzero seed the same build repeats
the same draws, but another standard library (another compiler or platform)
may draw different numbers with the same statistics. Seed 0 asks the
operating system for a fresh seed every run.

For each source the graph computes two running statistics, with `count` = n+1:

```text
mean[n]  = (x[0] + … + x[n]) / (n+1)                          (V)
lag1[n]  = (x[1]x[0] + x[2]x[1] + … + x[n]x[n−1]) / (n+1)     (V²)
```

The `Delay` before each product starts at 0 V, so the first product is 0.
`lag1` estimates the autocorrelation R(1) = E[x[n]x[n−1]], biased (divided
by the count, as MATLAB `xcorr(…,'biased')`).

## Predict, then run

Open [sp15_noise_correlation.s7diagram](sp15_noise_correlation.s7diagram) and run **8 s at 64 Hz**
(512 samples; sample n is shown at t = (n+1)/64 s). Predict before you look:

| At t = 7.9375 s (n = 507, four PRBS periods) | PRBS | Noise (95 % of seeds) |
| --- | --- | --- |
| mean | exactly 1/127 = 0.007874 V | 0 ± 1.96/√508 = ±0.087 V |
| lag-1 | exactly −3/508 = −0.005906 V² | 0 ± 0.087 V² |

The PRBS values are not estimates: over one period the sum is 64 − 63 = 1 V,
and the periodic autocorrelation of an m-sequence is 127 at lag 0 and −1 at
every other lag. The lag-1 sum over four periods is 4·(−1) minus the missing
first product x[0]·x[126] = (−1)(+1), so −3. Open **Running statistics**:
the PRBS curves settle exactly on those values at whole periods; the noise
curves wander and shrink like 1/√(n+1).

## Spectrum: flat by construction or flat on average

In **Signals**, choose the analysis interval **0 to 1.984375 s** (127 samples,
n = 0…126), **Analyze → Spectrum**, N = 127 (the full interval),
**Rectangular**, **Real (one-sided)**, **Remove mean off**, Quantity **PSD**.
Studio's PSD is a[k]|X[k]|²/(Fs·S2) with a = 2 except DC, S2 = N for the
rectangular window ([Studio spectrum](../../../docs/STUDIO_SPECTRUM.md)).

- **PRBS:** |X[k]|² = 128 for every k ≠ 0, so every bin is exactly
  2·128/(64·127) = **0.031496 V²/Hz**, and X[0] = 1. Flat by construction.
- **Noise:** the expected level is 2σ²/Fs = **0.03125 V²/Hz**, but each bin
  is a random draw: for Gaussian noise |X[k]|²/(Nσ²) is exponentially
  distributed, so about e⁻³ ≈ 5 % of the bins exceed three times the level.
  Flat only on average.

## Change one thing

Select `noise`, press **F4**, change **seed 15 → 16**, save a copy and rerun.
The PRBS and its statistics are unchanged; every noise value changes, but the
noise statistics stay inside the same bands. Now set **seed 0** and run
twice: the two noise records differ. A seed makes a run repeatable; it does
not make one run a proof of anything statistical.

## Independent verification

The [headless test](../../../s7tests/education_stochastic_smoke.cpp) runs the
saved graph through the production loader, validator, compiler and runtime
with the `s7noise` plugin. Its [reference](../../../s7tests/education_stochastic_reference.hpp)
is independent of the S7 elements:

- **Exact:** every PRBS sample against the sequence recurrence (not a shift
  register); every running mean and lag-1 value against sums of the
  recorded samples (1e−12); mean 1/127 and lag-1 −3/508 at n = 507; period
  127; a direct O(N²) DFT of one period gives |X[k]|² = 128 (1e−9).
- **Reproducibility:** seed 15 twice gives identical records on one build;
  seed 16 changes only the noise; seed 0 twice gives different records.
- **Statistics, 100 seeds (1001–1100):** z = mean·√508 and
  z = lag1·508/√507 are N(0, 1); their average must lie within ±3.89/√100
  and Σz² inside the chi-square(100) 99.99 % interval [54.11, 164.66]. The
  fraction of 127-point periodogram bins (k = 1…63, 6300 bins) above 3·Nσ²
  must contain e⁻³ = 0.049787 within its 99.99 % Wilson interval.

No single noise realization is used as evidence. The fixed seeds make the
test deterministic on one build; on another standard library each check
still passes with probability 0.9999.

```bash
cmake --build build --target s7tests_education_stochastic
ctest --test-dir build -R '^s7tests_education_stochastic$' --output-on-failure -V
```

## Extension

Change `prbs` to **order 15** and predict the mean over one period
(2¹⁵ − 1 = 32767 samples, 16384 highs). How long must you run, and why can a
deterministic sequence serve as a test signal for measuring a filter?

## Limitations

The noise samples are pseudo-random (std::mt19937 with
`std::normal_distribution`), not physical noise; they are repeatable per
build, not across compilers. The PRBS bit time is in seconds: at another
run rate it lasts a different number of samples, and a rate at which 1/64 s
is not a whole number of samples is refused. Studio's spectrum uses the
selected interval as given; with the interval not a whole period the PRBS
spectrum is no longer exactly flat.

## Sources

[MIT 6.011 (Spring 2018) lecture 15: Normal equations; random processes](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec15/)
and Oppenheim and Verghese, *Signals, Systems and Inference* course notes,
[chapter 9, Random processes](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap09/)
(MIT 6.011, Spring 2010) introduce random processes and correlation. PRBS7
x⁷ + x⁶ + 1 follows ITU-T Recommendation O.150 (as listed in
[Pseudorandom binary sequence](https://en.wikipedia.org/wiki/Pseudorandom_binary_sequence)).
The lag convention follows [MATLAB `xcorr`](https://www.mathworks.com/help/signal/ref/xcorr.html);
the PSD normalization follows [`scipy.signal.periodogram`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.periodogram.html)
with `scaling='density'`. This original S7 experiment illustrates the topic;
it reproduces no MIT problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Next: [IN01 — one run or many runs?](../IN01-ensemble-statistics/README.md)
[Return to the learning route](../../index.md).
