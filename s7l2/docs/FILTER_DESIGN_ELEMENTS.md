# Filter design elements

**Status:** implemented on 2026-11-29. The maintainer approved option B for
0.2.0 on 2026-11-29: `Biquad`, plus `AnalogPrototypeFilter` with
Butterworth, Chebyshev I and Bessel responses in all four bands. Chebyshev II
and elliptic designs remain later candidates.

Two primitive `s7core` elements turn analog filter parameters into digital
filters:
- **Source:** `s7core/include/s7/filter_design.hpp` and
  `s7core/src/filter_design.cpp`.
- **Run-time structure:** both are digital. Each runs as a cascade of
  second-order sections (transposed direct form II) with only z⁻¹ state:
  no integrators.
- **Before 0.2.0:** S7 had no such element. `FirFilter`/`IirFilter` take raw
  coefficients and refuse other rates. `FirstOrderLag`/`SecondOrderLowPass`
  are Euler-integrated analog models, and `AudioEqualizer` has fixed band
  frequencies.

## Elements and parameters

All parameters are ordinary element parameters, set in the Properties
dialog: Parameters, Controls or Advanced JSON. Metadata supplies the choices,
defaults and dial ranges.

### `Biquad`: one RBJ audio-EQ cookbook section, or a first-order section

| Parameter | Default | Meaning |
| --- | --- | --- |
| `kind` | `lowpass` | Second order: `lowpass`, `highpass`, `bandpass` (0 dB peak), `notch`, `allpass`, `peak`, `lowshelf`, `highshelf`. First order (`q` and `gain_db` unused): `lowpass1`, `highpass1`, `allpass1` |
| `frequency_hz` | 1000 | Corner or centre frequency; must be below half the run rate |
| `q` | 0.7071 | Quality factor, > 0, at most 100. 0.7071 gives a Butterworth low/high-pass and the steepest monotonic shelf |
| `gain_db` | 0 | −48 to +48 dB; used by `peak`, `lowshelf` and `highshelf` |

### `AnalogPrototypeFilter`: classic designs of order 1–12

| Parameter | Default | Meaning |
| --- | --- | --- |
| `response` | `butterworth` | `butterworth` (maximally flat), `chebyshev1` (equiripple passband), `bessel` (maximally flat group delay) |
| `band` | `lowpass` | `lowpass`, `highpass` (use `cutoff_hz`), `bandpass`, `bandstop` (use `low_hz` and `high_hz`) |
| `order` | 2 | Prototype order 1–12. Band-pass and band-stop filters have twice as many poles |
| `cutoff_hz` | 100 | Low-pass or high-pass edge: −3.01 dB for Butterworth and Bessel, −`ripple_db` for Chebyshev I |
| `low_hz`, `high_hz` | 50, 200 | Band edges: low < high < rate/2, with the same edge gains as `cutoff_hz` |
| `ripple_db` | 1 | Chebyshev I passband ripple, > 0 and at most 10 dB |

**Common rules:**

- **Types:** real and complex F32, F64 and F128 signals (pin `type` or let it
  be inferred). Coefficients are real, in the signal's component type, so a
  complex signal is filtered as its real and imaginary parts, exactly. F16 is
  refused: its coefficients are too coarse for useful designs.
- **Saved parameters:** F128 and C128 accept quoted decimals for frequency,
  Q, gain and ripple. S7 reads unquoted fractional values at binary64 precision.
- **State:** zero initial state. The current input feeds through, so a
  feedback loop through a filter still needs causal memory, as with
  `IirFilter`.

## Rate

The frequencies are physical, so both elements are **rate-following**
(doc/S7_Sample_Rate_Model.md section 8.2, ADR-022). They declare no rate. In
`Element::adopt_rate`, which runs before every run with the rate that rate
inference resolved, they compute their coefficients for that rate.

- **The same diagram works at any rate:** a 100 Hz cutoff stays at 100 Hz at
  1 kHz, 8 kHz or 48 kHz. The document keeps the design, not coefficients,
  so nothing drifts.
- **Too-high frequency:** a frequency that is not below half the run's rate
  is a validation error naming the element and the parameter, for example
  `Element 'filter' at 1000 Hz: cutoff_hz = 600 Hz is not below half the rate
  (500 Hz).`. The same value is valid at a higher rate.
- **Narrow types:** if rounding the coefficients to the signal's type would
  put a pole on or outside the unit circle, the element is refused and a
  wider type is suggested. Very low or very narrow filters in F32 can hit
  this: a Biquad at 0.01 Hz, Q 100, at 48 kHz.

## Method

- **`Biquad`:**
  - Second-order kinds use the RBJ cookbook formulas, which are the bilinear
    transform of analog second-order prototypes prewarped at
    `frequency_hz`.
  - First-order kinds are the bilinear transform of 1/(1+s), s/(1+s) and
    (1−s)/(1+s) with the same prewarping (added 2026-11-29 for
    `AudioEqualizer`'s shelves).
- **`AnalogPrototypeFilter`:**
  1. Normalized analog prototype poles and zeros (cutoff 1 rad/s):
     - Butterworth;
     - Chebyshev I: even orders start at −ripple at DC;
     - Bessel: roots of the reverse Bessel polynomial, scaled so the gain is
       −3.01 dB at 1 rad/s (SciPy's `norm='mag'`).
  2. Frequency transformation to the band at prewarped edges,
     Ω = 2·rate·tan(π·f/rate). Band filters use the geometric centre and the
     bandwidth of the prewarped edges.
  3. Bilinear transform, with zeros at infinity mapped to z = −1.
  4. Second-order sections:
     - the single real pole (odd orders) takes the nearest real zero first;
     - every other pole pair takes the nearest zero pair;
     - sections are ordered from the least to the most resonant;
     - each section is scaled to the same gain at a passband reference: DC,
       Nyquist (high-pass) or the band centre.

F32, F64, C32 and C64 use `long double` for design intermediates. F128 and
C128 use binary128 for the design, stored coefficients and stability check.

## Verification

`s7core_filter_design_smoke` computes every reference independently of the
design code:

1. **Bilinear identity:** for 1,470 designs, the digital magnitude at 160
   frequencies equals the analog prototype at the prewarped frequency, to
   1e-9 relative.
   - Designs: three rates; all responses, bands and orders 1, 2, 3, 4, 5, 8
     and 12; edges from 0.001 to 0.45 of the rate; three Chebyshev ripples.
   - References: closed-form Butterworth and Chebyshev I magnitudes. For
     Bessel, the full complex value, phase included, from the reverse Bessel
     polynomial built by its own recurrence, with its own −3 dB search.
2. **Defining points:**
   - −3.01 dB at Butterworth and Bessel edges and −ripple at Chebyshev edges,
     to 1e-10;
   - the Chebyshev low-pass stays inside its ripple band, with the right DC
     gain for even and odd orders.
3. **SciPy:** 21 designs in `s7core/tests/fixtures/filter_design_scipy.json`
   (generated by `tools/gen_filter_fixtures.py`, SciPy 1.18.1) agree in
   complex response to 1e-9 relative. The largest difference is 2.9e-10.
4. **`Biquad`:** 792 designs (every kind, four Q values, three gains, three
   frequencies, two rates) equal their analog prototypes as complex values.
   The test also checks:
   - notch zero, bandpass and peak gains at the centre;
   - unit magnitude for both allpasses;
   - −3.01 dB at first-order corners;
   - shelf DC and Nyquist gains.
5. **Measured response:** gains measured on sines by projection through
   compiled graphs match the designed response to 1e-9. The same element,
   unchanged, is −3.01 dB at its cutoff at both 1 kHz and 8 kHz.
6. **Types:** complex filtering equals real filtering of each part bit for
   bit; F32 and F128 agree with F64 within their rounding.
7. **Stability:** every section of every design has its poles inside the
   unit circle.
8. **Refusals:**
   - a frequency at or above half the rate, with the element and parameter
     named;
   - order 0 or 13, low ≥ high, zero ripple, zero Q, an unknown kind;
   - F16, refused by the filter rather than by a type conflict;
   - the F32 rounding case above.
9. **Binary128:** 12 order-12 prototypes match complex analog responses
   evaluated at 256-bit precision. Runtime tests check F128 Biquad and
   C128 prototype step responses for a cutoff difference of 2⁻⁸⁰ Hz.
   The tests also exercise stability where a `long double` round trip would
   lose precision.

Deliberately broken versions were all caught: no prewarping, no Bessel
normalization, no even-order Chebyshev gain, a sign error in the low shelf,
and a sign error in the first-order high-pass.

## Examples

[examples/filters](../examples/filters/README.md) holds a Butterworth
low-pass, a Bessel low-pass, a Chebyshev I band-pass and a Biquad notch.
Each is measured with the Frequency Response viewer, and the README gives
the values to check. `tools/generate_filter_examples.py` generates them;
ctest `s7core_filter_examples_current` checks that they are current.

## Uses

- SP07 (filter transfer functions) and SP13 (chirp and resonant filtering)
  can use designed filters instead of hand-entered coefficients.
- `AudioEqualizer` (version 2.0.0) is built from `Biquad` allpasses, so the
  G2 audio chain's equalizer follows the run's rate.
