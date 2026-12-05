# SP12 — Short events: wavelet or window?

**45 minutes · Intermediate · Prerequisites: [SP08](../SP08-dft-leakage/README.md), [SP11](../SP11-short-time-fourier/README.md).**
Current Linux S7/Studio development build. **Requires the optional plugins
`s7spectral` (FourierCoefficient) and `s7wavelet` (WaveletCoefficient)**,
built against the S7 SDK (see `s7spectral/README.md` and `s7wavelet/README.md`
in the source tree). Without them Studio reports the
missing plugins and the graph does not run.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Your question:** a short click and a steady tone are analyzed at a low
(8 Hz) and a high (32 Hz) frequency, once with a fixed half-second Fourier
window and once with a Morlet wavelet. Which method tells *when* the click
happened more precisely, and why does the answer depend on the frequency?

## Learning outcomes

1. Predict the support (in samples and seconds) of a fixed window and of a
   Morlet wavelet at two frequencies.
2. Measure each method's response to a single-sample click and locate its
   centre using the published delay.
3. Distinguish full-support coefficients from edge (partial-support) values.
4. Recognize a support longer than the record: no valid coefficient exists.

## The model

F_s = 256 Hz, 4 s, 1024 samples; sample n at model time t = n/F_s.

```text
input[n] = 0.1 sin(2π·8·t)·[n < 384]  +  4·[n = 640]        V
           (8 Hz tone until 1.5 s)       (click at 2.5 s)
```

The tone is an `AnalogOscillator` times a `StepGenerator` gate (1 → 0 at
1.5 s); the click is an `ImpulseGenerator` with area 1/64 V·s, i.e. one
sample of 4 V.

**Fourier coefficient** (`fourier8`, `fourier32`; window 0.5 s = 128
samples, hop one sample). When sample n completes a window,

F[n] = (2/128) Σ_{i=0}^{127} x[n−127+i] e^{−j2πf i/F_s},

a rectangular-window DFT bin at f with peak-amplitude normalization; it is
first available at n = 127 and holds its value before that (0).

**Morlet coefficient** (`wavelet8`, `wavelet32`; 6 cycles). The DC-corrected
Morlet wavelet ([definition](https://en.wikipedia.org/wiki/Morlet_wavelet)) is
truncated at ±4σ, σ = cycles/(2πf), with L = 2h+1 taps, h = ⌈4σF_s⌉, and
scaled so Σ|w|² = 1 (the plugin contract in `s7wavelet/README.md`):

W[n] = Σ_{j=0}^{2h} w_j x[n−j],  w_j ∝ e^{−u²/2}(e^{−j2πf τ_j} − e^{−cycles²/2}),
τ_j = (h − j)/F_s, u = τ_j/σ.

It describes the signal centred h samples earlier (`delay_samples` = h) and
`valid` = 1 only once all L taps have seen input (n ≥ 2h).

The graph shows magnitudes (`ComplexToMagnitudePhase`) in two Scopes and
the two `valid` flags in a third.

## Predict, then run

| Analysis | Support | First full value | Click footprint | Click peak |
| --- | --- | --- | --- | --- |
| Fourier, 8 or 32 Hz | 128 samples = 0.5 s | n = 127 | n = 640…767, constant 0.0625 | 2·4/128 = 0.0625 |
| Wavelet 8 Hz (h = 123) | 247 samples = 0.965 s | n = 246 | n = 640…886 | 0.5435 at n = 763 |
| Wavelet 32 Hz (h = 31) | 63 samples = 0.246 s | n = 62 | n = 640…702 | 1.0870 at n = 671 |

- The **window** is the same length at every frequency: 4 cycles at 8 Hz,
  16 cycles at 32 Hz. The **wavelet** always holds 6 cycles, so it is four
  times shorter at 32 Hz than at 8 Hz. High-frequency wavelets locate
  events in time better; low-frequency ones resolve frequency better.
- Subtract `delay_samples`: both wavelet peaks point back to n = 640, the
  click. The Fourier footprint is flat; the click can be anywhere in its
  0.5 s window.
- The tone: |F8| = 0.1 V exactly (4 whole cycles per window) from n = 127 to
  383; |F32| is zero to rounding (bins are orthogonal). |W8| ≈ 0.5204 once
  valid; it is **not** a tone amplitude (the README of `s7wavelet` says so).
  |W32| sees the 8 Hz tone only below 1e−5.

Open [sp12_wavelet_stft.s7diagram](sp12_wavelet_stft.s7diagram), run **4 s at 256 Hz** and open
**Wavelet magnitude**, **Fourier magnitude** and **Full support**.

## Edit: more cycles

Select `wavelet32`, press **F4**, set **cycles 6 → 12**, save a copy, reopen
and rerun. Predict h = ⌈4·12/(2π·32)·256⌉ = 62, so L = 125 ≈ the Fourier
window: `valid` from n = 124 and a click footprint n = 640…764 with
peak 0.7686 at n = 702. The time resolution is now that of the window.

## Edges and failure

- **Edges:** before `valid` = 1 the wavelet sums only the samples it has
  seen (zeros before n = 0). These partial values are not coefficients of
  the signal; at n = h, |W8| = 0.261, half the full value.
- **Support longer than the record:** set `wavelet8` **frequency_hz 8 → 1**.
  Now h = 978 and L = 1957 samples > 1024: `valid` never becomes 1 in a 4 s
  run. Every value you see is an edge value.
- **Above Nyquist:** set `wavelet32` frequency_hz to 200 Hz (> 128 Hz).
  The graph is refused before it runs.

## Independent checks

`s7tests_education_wavelet_stft` (the same test program with argument
`SP12`) loads the two plugins built by the `s7spectral_sdk_smoke` fixture,
runs the saved graph and compares every observed sample with an oracle in
`education_signals_later_reference.hpp`: long-double Morlet taps from the
formula above and direct sums, never plugin code (1e−10). It then checks the
supports, footprints, peaks and delays in the table, the cycles edit, the
1 Hz "never valid" case and the refused 200 Hz case. Without the plugins the
test reports **skipped** (exit 77), not passed.

```bash
cmake --build build --target s7tests_education_signals_later s7runtime_plugin_sdk_smoke
ctest --test-dir build -R '^(s7spectral_sdk_smoke|s7tests_education_wavelet_stft)$' --output-on-failure -V
```

## Limitations

Each element analyses one frequency; a full scalogram or spectrogram is a
Studio analysis window ([time–frequency guide](../../../examples/time_frequency/README.md)).
Wavelet magnitudes are not calibrated amplitudes or PSD. The Fourier window
is rectangular (SP09 shows how a taper changes leakage).

## Sources

- MIT 18.327, [Wavelets, Filter Banks and Applications](https://ocw.mit.edu/courses/18-327-wavelets-filter-banks-and-applications-spring-2003/),
  Spring 2003 (G. Strang, K. Amaratunga): wavelets as localized basis
  functions for short-time events (course description; checked 2026-11-30).
- [MIT 6.300, Fall 2025, Short-Time Fourier Transform](https://sigproc.mit.edu/_static/fall25/lectures/Short-Time_Fourier_Transform.pdf), PDF pages 3–7 (window and hop).
- [Morlet wavelet](https://en.wikipedia.org/wiki/Morlet_wavelet), Wikipedia:
  the admissibility-corrected form with κ = e^{−σ²/2}.

This original S7 experiment illustrates these topics; it does not reproduce
an MIT problem or imply endorsement. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [SP11](../SP11-short-time-fourier/README.md). Next: [SP13](../SP13-chirp-resonance/README.md).
[Return to the learning route](../../index.md).
