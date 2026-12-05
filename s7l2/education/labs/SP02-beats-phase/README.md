# SP02 — Two close tones make a beat

**30 minutes · Beginner · Prerequisites: [SP01](../SP01-fourier-synthesis/README.md), [SP03](../SP03-aliasing/README.md).**
Current Linux S7/Studio development build; no hardware or plugin required.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Your question:** two steady tones, 10 Hz and 12 Hz, add up to a sound
that swells and fades twice a second. Where does that slow rhythm come
from, what does a phase change do to it, and can sampling invent a
different one?

## Learning outcomes

1. Predict the beat (envelope) period 1/|f₂ − f₁| and the times of its nulls.
2. Build the sum and the product form of one trigonometric identity and show
   that they agree at every sample (residual within rounding).
3. Predict how a phase change of one tone shifts the beat in time.
4. Explain why a sample rate below twice the highest tone changes the
   *apparent* beat, although the identity still holds sample by sample.

## The model

All times are model times t = n/F_s, with the first sample n = 0 at t = 0
(Scope draws sample n at (n+1)/F_s). F_s = 128 Hz, 2 s, 256 samples.

```text
tone_low[n]  = sin(2π·10·t)            V
tone_high[n] = sin(2π·12·t + φ)        V      φ = 0 in the saved graph
sum[n]       = tone_low + tone_high
carrier[n]   = sin(2π·11·t + φ/2)
envelope[n]  = 2 sin(2π·1·t + π/2 + φ/2) = 2 cos(2π t + φ/2)
product[n]   = carrier · envelope
residual[n]  = sum − product
```

The identity is NIST DLMF
[(4.21.6)](https://dlmf.nist.gov/4.21#E6): sin u + sin v =
2 sin((u+v)/2) cos((u−v)/2). With u = 2π·10t and v = 2π·12t + φ,
(u+v)/2 = 2π·11t + φ/2 and (u−v)/2 = −(2πt + φ/2); cosine is even. The
**carrier** is the 11 Hz average frequency; the **envelope** is the slow
factor. |sum| follows |envelope|, which repeats every 1/(12 − 10) = 0.5 s:
that is the beat period, although the envelope oscillator itself runs at
1 Hz (its sign flips at each null).

Elements: four `AnalogOscillator`s (`tone_low`, `tone_high`, `carrier`,
`envelope`), an `Adder` (`sum`), a `Multiply` (`product`) and an `Adder`
with weights [1, −1] (`residual`). All are stateless; nothing is delayed.

## Predict, then run

| n | t (s) | sum (V) |
| --- | --- | --- |
| 0 | 0 | 0 |
| 1 | 0.0078125 | 1.026967 |
| 2 | 0.015625 | 1.755349 |
| 3 | 0.0234375 | 1.975970 |

- Beat nulls (envelope = 0) at t = 0.25, 0.75, 1.25, 1.75 s; |sum| peaks
  near 2 V around t = 0, 0.5, 1.0, 1.5 s.
- The residual stays below 1e−12 V: the two forms are one function.

Open [sp02_beats_phase.s7diagram](sp02_beats_phase.s7diagram), run **2 s at 128 Hz** and open the
Scopes **Two tones** and **Sum, product and envelope**. `sum` and `product`
overlap on purpose; hide one in the legend to see the other.

## Change the phase of one tone

Select `tone_high`, press **F4**, set **phase 0 → 1.5707963267948966**
(π/2 rad), save a copy, reopen and rerun.

- The beat keeps its 0.5 s period but moves **earlier by
  φ/(2π·2 Hz) = 0.125 s**: nulls at 0.125, 0.625, 1.125, 1.625 s.
- The residual is no longer zero (up to √2 ≈ 1.414 V): the product branch
  still describes φ = 0. Repair it with the identity: `carrier` phase
  π/4 (0.7853981633974483) and `envelope` phase 3π/4 (2.356194490192345).
  The residual returns to rounding level.

A phase shift of one tone moves the beat; it does not change its period or
its depth. A change of frequency difference does.

## Failure: sample too slowly

Restore φ = 0 and change the Run frequency **128 → 21 Hz** (2 s, 42 samples).
Nyquist is now 10.5 Hz: the 10 Hz tone is below it, the 12 Hz tone is not.

- At t = n/21, sin(2π·12n/21) = −sin(2π·9n/21), so the samples of `sum`
  equal sin(2π·10n/21) − sin(2π·9n/21): tones at **10 and 9 Hz**.
- The **apparent** beat is 1 Hz (nulls at 0, 1, 2 s), not 2 Hz. A direct DFT of
  the 42 samples (0.5 Hz bins, peak-amplitude normalization 2/N) has 1 V at
  9 Hz and 10 Hz and nothing at 12 Hz.
- The residual is **still zero**: the identity holds at every instant,
  so it holds at any sample instant. Sampling did not break the algebra; it
  changed which continuous signals the samples can represent
  ([SP03](../SP03-aliasing/README.md)).

## Independent checks

The headless test (`s7tests/education_signals_later_smoke.cpp`) loads the saved graph with the production
loader, validates, compiles and runs it, and compares every observed sample
with long-double closed forms from `education_signals_later_reference.hpp`
(no S7 code): 1e−10 V for sources, sum and product; |residual| < 1e−12 V.
It repeats the phase edit and its repair, the 21 Hz run (samples equal the
10/9 Hz alias form; direct DFT peaks of 1 V at 9 and 10 Hz within 1e−10)
and the equal-frequency extension below.

```bash
cmake --build build --target s7tests_education_signals_later
ctest --test-dir build -R '^s7tests_education_signals_later$' --output-on-failure -V
```

The Studio workflow test opens the graph, follows the guide link, runs,
checks every journal sample against the same references, edits `tone_high`
phase with F4, saves, reopens and reruns.

## Extension

Set `tone_high` **frequency_hz 12 → 10** and **phase 2.0943951023931953**
(2π/3). Predict before running: no beat at all, and a constant amplitude
2 cos(φ/2) = 1 V. Two tones of *equal* frequency only change amplitude and
phase; *nearby* frequencies make a beat.

## Limitations

These are generated sequences, not acoustic signals; S7 does not model
hearing. Straight lines between Scope samples are drawing aids. The 21 Hz
experiment only shows aliasing of known tones; it is not an anti-aliasing design.

## Sources

- MIT 8.03SC Physics III, Fall 2016, [Lecture 5: Beat phenomena](https://ocw.mit.edu/courses/8-03sc-physics-iii-vibrations-and-waves-fall-2016/pages/part-i-mechanical-vibrations-and-waves/lecture-5/);
  the [typed notes](https://ocw.mit.edu/courses/8-03sc-physics-iii-vibrations-and-waves-fall-2016/resources/mit8_03scf16_lec5/),
  PDF pages 2–3, write a sum of two cosines as a product and name the
  high-frequency carrier and the low-frequency beat (checked 2026-11-30).
- [MIT 6.003 lecture 21: Sampling](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec21/), Fall 2011, for aliasing.
- NIST Digital Library of Mathematical Functions, [§4.21(i), eq. 4.21.6](https://dlmf.nist.gov/4.21#E6).

This original S7 experiment illustrates these topics; it does not reproduce
an MIT problem or imply endorsement. No MIT PDF is bundled.
Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [SP01](../SP01-fourier-synthesis/README.md). Next: [SP03](../SP03-aliasing/README.md).
[Return to the learning route](../../index.md).
