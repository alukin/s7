# IN03 — Where does the power live?

**60 minutes · Intermediate · Prerequisites: [SP09](../SP09-window-normalization/README.md), [SP15](../SP15-noise-correlation/README.md), [IN01](../IN01-ensemble-statistics/README.md).**
Needs the `s7noise` plugin (built with S7 and found by Studio automatically).
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; see [development evidence](../../EVIDENCE.md).

**Your question:** a 1 V tone carries 0.5 V² and the noise 1 V². On a power
spectral density plot one is a tall spike and the other a low ragged floor.
Which height means what, and why does one change with the FFT length while
the other does not?

## The model

```text
tone    t[n] = sin(2π·8·n/64)  V            (AnalogOscillator, 1 V, 8 Hz)
noise   w[n] ~ N(0, σ²), σ = 1 V            (seed 3)
signal  x[n] = t[n] + w[n]
mean square[n] = (x[0]² + … + x[n]²)/(n+1)  V²   (Multiply, Accumulator, Divider)
```

Fs = 64 Hz, run 16 s (N = 1024 samples). The total power is
0.5 + 1 = **1.5 V²**; the running mean square approaches it with standard
deviation √(2σ⁴N + 4σ²Σt²)/N = **0.0625 V²** at the end.

## PSD conventions used here

One-sided density, periodic window w (Studio and `scipy.signal.periodogram`
with `scaling='density'`, `detrend=False`):

```text
X[k] = Σ w[n] x[n] e^{−j2πkn/N},  S1 = Σ w,  S2 = Σ w²
PSD[k] = a[k] |X[k]|² / (Fs·S2)   V²/Hz,  a = 2 except DC and Nyquist
bin spacing Δf = Fs/N;   Σ PSD[k]·Δf = Σ w²x² / Σ w²   (the window-weighted mean square)
ENBW = Fs·S2/S1²  (Hann: 1.5·Fs/N)
```

## Predict, then run

Open [in03_power_spectral_density.s7diagram](in03_power_spectral_density.s7diagram), run **16 s at 64 Hz**, open
**Record, then analyze PSD**, and analyze `signal` with Spectrum → **Hann**,
**Real (one-sided)**, **Remove mean off**, Quantity **PSD**, **Linear**:

| Analysis | N | Δf | ENBW | Noise floor (expected) | Tone bin at 8 Hz (expected, one standard deviation) |
| --- | --- | --- | --- | --- | --- |
| 0–4 s | 256 | 0.25 Hz | 0.375 Hz | 2σ²/Fs = **0.03125 V²/Hz** | (A²/2)/ENBW + floor = **1.365 V²/Hz** (σ 0.29) |
| 0–16 s | 1024 | 0.0625 Hz | 0.09375 Hz | **0.03125 V²/Hz** | **5.365 V²/Hz** (σ 0.58) |

The noise density does not depend on N: more samples give more bins of the
same height. The tone's *power* does not depend on N either, but a density
spreads it over the bandwidth ENBW, which shrinks as 1/N — so the spike grows
4× from N = 256 to 1024. Read a tone as power, noise as density: with
Quantity **Power / bin** the Hann peak bin is (A²/2)·S1²/(N·S2) = **0.333 V²**
at any N, and the three main-lobe bins (ratios 1 : ¼ : ¼) sum to 0.5 V². Integrate the PSD (sum × Δf): you get the weighted mean
square, close to 1.5 V².

## The periodogram does not settle

Analyze `noise` alone, N = 1024, **Rectangular**, PSD. The bins scatter
from almost 0 to several times 0.03125 V²/Hz. For Gaussian white noise each
interior bin |X[k]|²/(Nσ²) is exponentially distributed: its standard
deviation equals its mean **whatever N is**, and a fraction e⁻³ ≈ 5 % of bins
exceed three times the true level. A longer record gives finer bins, not a
smoother estimate.

Averaging does reduce the scatter. Split the 1024 samples into 16
non-overlapping 64-sample segments (16 analysis intervals of 1 s) and average
their periodograms (Bartlett's method; `scipy.signal.welch` with
`window='boxcar'`, `noverlap=0`, `detrend=False`). Each averaged bin is a
Gamma(16)/16 variable: relative standard deviation 1/4, and only 3.4 % of
bins exceed 1.5 times the level (none above 3 in practice). The price is a
bin spacing of 1 Hz instead of 0.0625 Hz. The Live Oscilloscope's Spectrum
tab can average live (**Block mean**, K spectra, hop N/2 with the chosen
window — a Welch-style average; see [Studio spectrum](../../../docs/STUDIO_SPECTRUM.md)).

## Change one thing

F4 on `tone`: amplitude 1 → **2 V**. Predict the mean square (2 + 1 = 3 V²),
the tone bin (four times the tone part) and the noise floor (unchanged).

## Independent verification

The [headless test](../../../s7tests/education_stochastic_smoke.cpp) runs the
saved graph with the production runtime and `s7noise`, and computes every
spectrum with its own direct O(N²) DFT (no production FFT):

- **Exact (every run):** tone = sin(2π·8n/64) (1e−11), signal = tone +
  noise, the running mean square from the recorded signal; the 2 V tone
  edit; the integrated one-sided Hann PSD equals Σw²x²/Σw² (1e−10).
- **40 seeds (1–40)**, each check at 99.99 %:
  the Hann PSD at 8 Hz for N = 256 and N = 1024 against the exact mean and
  standard deviation of |a + Z|² (a = A·S1/2, Z circular Gaussian with
  E|Z|² = σ²S2); the final mean square against 1.5 V² (exact mean and
  variance, z/chi-square(40)); the fraction of rectangular 1024-point noise
  bins (k = 1…511, 20440 bins) above 3·Nσ² against e⁻³ = 0.049787 (Wilson);
  the 16-segment Bartlett bins (k = 1…31, 1240 values) above 1.5 against
  the Erlang tail P(Gamma(16) > 24) = 0.034400 (Wilson), and their mean
  against 1 (z, standard error 1/(4√1240)).

```bash
cmake --build build --target s7tests_education_stochastic
ctest --test-dir build -R '^s7tests_education_stochastic$' --output-on-failure -V
```

## Limitations

Studio's recorded-Scope spectrum analyzes one selected interval (a single
periodogram); averaging across intervals is done by you or by the Live
Oscilloscope. Its live block average processes the latest available hops and
can skip some; it is not guaranteed to equal an offline Welch estimate.
`scipy.signal.welch` and `periodogram` subtract the mean by default
(`detrend='constant'`); Studio does not unless **Remove mean** is selected.

## Sources

[MIT 6.011 (Spring 2018) lecture 18: Power spectral density](https://ocw.mit.edu/courses/6-011-signals-systems-and-inference-spring-2018/resources/mit6_011s18lec18/);
Oppenheim and Verghese course notes,
[chapter 10, Power spectral density](https://ocw.mit.edu/courses/6-011-introduction-to-communication-control-and-signal-processing-spring-2010/resources/mit6_011s10_chap10/),
sections 10.1 and 10.2 (the periodogram, the Einstein-Wiener-Khinchin
theorem, and averaging periodograms of several realizations). Normalization:
[`scipy.signal.periodogram`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.periodogram.html)
and [`scipy.signal.welch`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.welch.html)
(`scaling='density'`, V²/Hz; one-sided adds the negative frequencies). This
original S7 experiment illustrates the topic; it reproduces no MIT problem.
Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [IN02](../IN02-correlation-delay/README.md). Next: [IN04 — identify a filter with noise](../IN04-random-lti/README.md)
[Return to the learning route](../../index.md).
