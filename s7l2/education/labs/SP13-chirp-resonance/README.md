# SP13 — Sweeping through a resonance

**45 minutes · Intermediate · Prerequisites: [SP07](../SP07-filter-transfer/README.md), [SP11](../SP11-short-time-fourier/README.md).**
Current Linux S7/Studio development build; no hardware or plugin required.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Your question:** a tone whose frequency rises slowly passes through a
resonant filter. Does the output amplitude simply trace the filter's
magnitude response |H(f)|? When does the largest response happen, and what
goes wrong when the sweep is fast?

## Learning outcomes

1. Compute the RBJ band-pass coefficients and |H(f)| at a few frequencies.
2. Predict the time at which the sweep crosses the resonance and the small,
   predictable delay of the response peak.
3. Measure the envelope with a quadrature pair and compare it with |H(f)|.
4. Recognize a sweep that is too fast: lower peak, ringing, and an envelope
   that no longer follows |H(f)|.

## The model

F_s = 256 Hz, 12 s, 3072 samples; sample n is at model time t = n/F_s
(Scope draws it at (n+1)/F_s).

**Sweep.** Two `ChirpGenerator`s, linear, 8 → 56 Hz in `sweep_time` = 12 s,
amplitude 1 V. `chirp_cos` has phase π/2 (a cosine), `chirp_sin` phase 0.
The source uses the discrete frequency f[n] = 8 + 48·n/N Hz (N = 12·256) and
advances its phase by f[n]/F_s cycles per sample
([S7 frequency sweeps](../../../docs/SIGNAL_SOURCES.md#frequency-sweeps)), so

```text
θ[n] = 2π (8 n + 48 n(n−1)/(2N)) / F_s,   chirp_cos = cos θ[n],  chirp_sin = sin θ[n]
```

The sweep reaches f_r = 32 Hz at **t_r = 6 s** (rate k = 4 Hz/s).

**Filter.** Two identical `Biquad`s, kind `bandpass` (0 dB peak), 32 Hz,
Q = 8. The [Audio EQ Cookbook](https://www.w3.org/TR/audio-eq-cookbook/)
(R. Bristow-Johnson; W3C Working Group Note, 8 June 2021) gives, with
ω₀ = 2π·32/256 = π/4 and α = sin ω₀/(2Q) = 0.0441942:

```text
b = [α, 0, −α]/(1+α) = [0.0423237, 0, −0.0423237]
a = [1, −2cos ω₀, 1−α]/(1+α) = [1, −1.3543588, 0.9153526]
```

|H| = 1 at 32 Hz; 0.0315 at 8 Hz, 0.1183 at 20 Hz, 0.1631 at 44 Hz,
0.0844 at 56 Hz. Bandwidth B = f_r/Q = 4 Hz; the resonance's envelope time
constant is τ = 2Q/ω_r = 1/(πB) = 0.0796 s.

**Envelope.** Each filter sees one of a cosine/sine pair, so by linearity
`resonator_cos` + j·`resonator_sin` is the response to e^{jθ[n]}. The graph
squares both outputs, adds and takes `MathFunction` sqrt: `envelope`. For a
fixed tone it equals |H(f)| exactly after the start transient.

## Predict, then run

- Away from the resonance (|f − 32| > 12 Hz, after the first 0.65 s) the
  envelope follows |H(f[n])| within **0.0003**: at t = 3 s (f = 20 Hz)
  it is 0.1180 vs |H| = 0.1183.
- Near the resonance it does not follow |H| sample by sample: the filter
  needs about τ to respond, and the frequency moves meanwhile.
- **Peak delay.** For a slow sweep, write H near resonance as
  1/(1 + jτ(ω − ω_r)) (one resonant pole pair) and expand the response to a
  slowly swept tone to first order in the sweep rate. The envelope peak then
  arrives **2τ = 0.159 s after t_r**. This expansion is an S7 derivation
  from the single-resonance model, shown in the guide's extension; the test
  checks it only within a band. Expect the peak 0.990 at t = 6.160 s.

Open [sp13_chirp_resonance.s7diagram](sp13_chirp_resonance.s7diagram), run **12 s at 256 Hz** and open
**Sweep and response (V)** and **Envelope versus time**. Zoom to 5.5–7 s.

## Failure: sweep too fast

Set **sweep_time 12 → 0.75 s** on **both** `chirp_cos` and `chirp_sin` (F4),
save a copy, reopen and rerun (12 s; the sweep now holds 56 Hz after 0.75 s).

- The resonance is crossed in 0.06 s, less than τ. The peak falls to
  **0.771** at t = 0.457 s.
- After the crossing the filter rings at 32 Hz while the input is at 56 Hz:
  the envelope beats at 24 Hz and departs from |H(f)| by up to 0.066 even far
  from resonance, until the ringing decays (e^(−t/τ)).
- Late in the run the envelope settles at |H(56 Hz)| = 0.0844.

A swept-sine "frequency response" is only as good as the sweep is slow
compared with the system's settling time.

## Independent checks

The headless test (`s7tests/education_signals_later_smoke.cpp`) runs the
saved graph and compares every observed sample with an oracle that computes
the chirp in closed form, the cookbook coefficients and a direct-form-I
recurrence in long double, without S7 code (1e−9 V). Then:

- **quasi-steady:** |envelope − |H(f[n])|| < 0.002 away from resonance;
- **refinement:** the largest deviation near resonance roughly halves when
  the sweep is twice as slow (12 s vs 6 s: ratio between 1.5 and 2.5);
- **peak:** ≥ 0.98, delayed by 1.5τ…2.5τ after t_r;
- **fast sweep:** peak < 0.8 and far-from-resonance deviation > 0.03.

```bash
cmake --build build --target s7tests_education_signals_later
ctest --test-dir build -R '^s7tests_education_signals_later$' --output-on-failure -V
```

## Extension

1. Change both filters' **q 8 → 4**. τ halves; predict the peak delay (0.08 s)
   and whether the 12 s sweep is now "slower" relative to the filter.
2. The derivation: for x = e^{jθ(t)} with θ̇ = ω(t) and ω̇ = α,
   y ≈ e^{jθ}[H(ω) − (jα/2) H″(ω)]. With H = 1/(1 + jx), x = τ(ω − ω_r),
   |y|² ≈ 1/(1+x²) + 4ατ²x/(1+x²)³, whose maximum is at x = 2ατ², i.e. a
   frequency offset 2ατ reached 2τ later. Check each step yourself.

## Limitations

The envelope uses a quadrature pair; one real chirp alone does not give it
sample by sample. The 2τ delay is a first-order slow-sweep result; the test
does not claim it for the fast sweep. Results are for this digital
filter; an analog resonator with the same Q is close but not identical.

## Sources

- R. Bristow-Johnson, ed. R. Toy, [Audio EQ Cookbook](https://www.w3.org/TR/audio-eq-cookbook/),
  W3C Working Group Note, 8 June 2021: BPF (constant 0 dB peak gain).
- [MIT 6.003 lecture 11: Continuous-time frequency response and Bode plots](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec11/), Fall 2011.
- [MIT 6.300, Fall 2025, Short-Time Fourier Transform](https://sigproc.mit.edu/_static/fall25/lectures/Short-Time_Fourier_Transform.pdf) for chirps and time-varying frequency.
- [S7 filter design elements](../../../docs/FILTER_DESIGN_ELEMENTS.md).

This original S7 experiment illustrates these topics; it does not reproduce
an MIT problem or imply endorsement. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [SP12](../SP12-wavelet-stft/README.md). Next: [SP14](../SP14-coherent-am/README.md).
[Return to the learning route](../../index.md).
