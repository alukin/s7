# SP04 — A converter: hold, then round

**45 minutes · Intermediate · Prerequisites: [SP03](../SP03-aliasing/README.md), [FN01](../FN01-unit-delay/README.md).**
Current Linux S7/Studio development build; no hardware or plugin required.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Your question:** an analog-to-digital converter does two things: it holds
the input at its own, slower clock, and it rounds the held value to one of
2^b levels. How large is each error, and how good is the textbook rule
"SQNR = 6.02 b + 1.76 dB"?

## Learning outcomes

1. Predict the held staircase from the clock: which model samples are taken
   and for how long each value is held.
2. Predict the step Δ = 2·FS/2^b and show |quantization error| ≤ Δ/2 inside
   the converter range.
3. Measure the signal-to-quantization-noise ratio of a near-full-scale sine
   for 4 and 8 bits and compare it with 6.02 b + 1.76 dB.
4. Recognize clipping: an input beyond full scale breaks the Δ/2 bound.

## Two rates, both explicit

The graph runs at the **model rate F_s = 4096 Hz**: it stands for the
continuous input. The converter samples at **F_c = 512 Hz**, set by a
`PulseGenerator` (`clock`, 512 Hz, duty 0.5): its phase advances by
512/4096 = 1/8 cycle per model step, so it is high for n mod 8 ∈ {0…3} and
rises at n = 0, 8, 16, …. Nothing here resamples implicitly; the converter
rate is a visible element (see `doc/S7_Sample_Rate_Model.md` in the source tree).

```text
source[n] = 0.99 sin(2π·31·n/4096 + 0.25)          V
hold[n]   = source[8⌊n/8⌋]                         (SampleHold, rising_edge)
adc_b[n]  = (k + ½)Δ,  k = clamp(⌊hold[n]/Δ⌋, −2^(b−1), 2^(b−1)−1),
            Δ = 2·1 V/2^b                          (Quantizer, mid_rise, full_scale 1)
error_b   = adc_b − hold        hold_error = hold − source
```

The quantizer is the linear uniform mid-rise characteristic of
[Spors' DSP notes](https://github.com/spatialaudio/digital-signal-processing-lecture)
(quantization chapter), bounded like MATLAB `uencode(x, b, 1, "signed")`
([S7 definition](../../../docs/SAMPLING_ELEMENTS.md)). `SampleHold` feeds
through: a value taken at step n is visible at step n.

Why 31 Hz? In one second the converter takes 512 samples of 31 whole cycles.
31 is odd and prime to 512, so all 512 phases are different and the error
is spread over many levels. Lundberg's MIT ADC-testing notes
(PDF pages 11–12) explain this choice of coherent, prime-cycle test signals.

Energies: `signal_energy` = Σ hold², `error4_energy` = Σ error4²,
`error8_energy` = Σ error8² (`Multiply` then `Accumulator`, running sums).
**SQNR_b = 10 log10(signal_energy / error_b_energy)** at the last sample.

## Predict, then run

| Quantity | 4 bits | 8 bits |
| --- | --- | --- |
| Δ (V) | 0.125 | 0.0078125 |
| largest \|error\| (bound Δ/2) | 0.06228 | 0.003875 |
| SQNR measured on this record (dB) | 25.671 | 50.109 |
| 6.02 b + 1.76 + 20 log10(0.99) (dB) | 25.753 | 49.833 |

- First held value: source[0] = 0.99 sin(0.25) = 0.244930 V for n = 0…7;
  the 4-bit output is 0.1875 V (k = 1). The next value, 0.583595 V, appears at n = 8.
- `signal_energy` ends at 4096 · 0.99²/2 = 2007.2448 V² (exact for whole cycles).
- `hold_error` reaches 0.328 V, below A·2π·31·7/4096 = 0.3295 V: holding
  for 8 model steps costs far more than 8-bit rounding.

Open [sp04_quantization_hold.s7diagram](sp04_quantization_hold.s7diagram), run **1 s at 4096 Hz**, and open
**Converter staircase (V)**, **Converter errors (V)** and **Running energy (V²)**.
Zoom the staircase to 0–0.05 s to see each held value last 8 model samples.

## Measure SQNR

Read the last values of the three energies and compute SQNR_b. The
textbook rule assumes a full-scale sine and a quantization error that is
uniform on [−Δ/2, Δ/2] and uncorrelated with the input, so its rms is Δ/√12
([Lundberg](https://www.mit.edu/~klund/A2Dtesting.pdf), PDF page 6, where
SNR = 20 log(2^N √1.5) = 6.02 N + 1.76 dB). Our sine is 0.99 of full scale
(−0.087 dB). The measured values differ from the rule by 0.08 dB (4 bits)
and 0.28 dB (8 bits): the error of a deterministic sine is not exactly
uniform. The test accepts **±0.5 dB**, less than a tenth of one bit (6.02 dB),
so the check still separates the two word lengths.

Change `adc4` **bits 4 → 6** and predict about 12 dB more: this record gives 38.083 dB.

## Failure: overdrive the converter

Select `source`, press **F4**, set **amplitude 0.99 → 1.2**, save a copy,
reopen and rerun.

- The 4-bit output cannot exceed (2^3 − ½)Δ = 0.9375 V; above it the error
  grows with the input, to **0.262 V = 2.1 Δ** (8 bits: 0.204 V = 26 Δ).
- SQNR collapses to **16.44 dB** (4 bits) and **19.39 dB** (8 bits); more bits
  no longer help, because the error is now clipping, not rounding.

This is a model limit, not a runtime fault: an ideal converter saturates.

## Independent checks

The headless test (`s7tests/education_signals_later_smoke.cpp`) runs the
saved graph through the production loader, validator, compiler and runtime.
Its oracle (`education_signals_later_reference.hpp`) recomputes the clock
from the pulse definition, the hold, the mid-rise quantizer and the energies
in long double, without S7 code. Checks:

- every source, hold and error sample within 1e−10 V; quantized outputs
  equal (no input lies within 4.8e−6 V of a decision threshold, so rounding
  cannot flip a level); energies within 1e−10 relative;
- hold[n] equals the observed source at 8⌊n/8⌋ exactly, and changes only at n ≡ 0 (mod 8);
- |error_b| ≤ Δ/2 for every sample, SQNR within 0.5 dB of the rule for 4, 6 and 8 bits;
- the overdriven run: |error_4| > Δ/2 and the predicted SQNR values.

```bash
cmake --build build --target s7tests_education_signals_later
ctest --test-dir build -R '^s7tests_education_signals_later$' --output-on-failure -V
```

## Extension

Change `adc4` **characteristic** to `mid_tread`. Mid-tread has a level at 0 V
and its largest output is FS − Δ = 0.875 V: predict which inputs now exceed
the Δ/2 bound at amplitude 0.99, and why mid-rise was the fair choice here.

## Limitations

This is an ideal converter: no aperture jitter, thermal noise, nonlinearity
or anti-alias filter. The "continuous" input is itself sampled at 4096 Hz. The
staircase is the zero-order-hold output, not a reconstruction filter.
SQNR is measured on one deterministic record; it is not a statistical estimate.

## Sources

- [MIT 6.003 lecture 22: Sampling and quantization](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec22/),
  Fall 2011; the notes cover reconstruction (PDF page 3) and quantization in
  bits (PDF pages 7–8, 12–13) (checked 2026-11-30).
- Kent H. Lundberg, [Analog-to-Digital Converter Testing](https://www.mit.edu/~klund/A2Dtesting.pdf),
  MIT course notes: ideal SNR 6.02 N + 1.76 dB (PDF page 6) and coherent,
  prime-cycle test records (PDF pages 11–12).
- S. Spors, [Digital Signal Processing lecture notes](https://github.com/spatialaudio/digital-signal-processing-lecture),
  "Characteristic of a linear uniform quantizer" (CC-BY-4.0).

This original S7 experiment illustrates these topics; it does not reproduce
an MIT problem or imply endorsement. No external PDF is bundled.
Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [SP03](../SP03-aliasing/README.md). Next: [SP05](../SP05-convolution/README.md).
[Return to the learning route](../../index.md).
