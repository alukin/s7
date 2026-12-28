# Frequency shifter

**Status:** implemented for 0.2.0 on 2026-11-29 (below). The maintainer decided the choices on
2026-11-29 (section 7):
- module `s7core`;
- the shift as a parameter and also as a signal input;
- a 64-bit accumulator with a rotator;
- an offline example plus a live `fm_receiver` check.

**Implemented on 2026-11-29:**
- `s7core/include/s7/frequency_shifter.hpp`;
- tests `s7core_frequency_shifter_smoke` and `s7radio_channel_select_smoke`;
- the offline example `examples/sdr/fm_channel_select.s7diagram`;
- `fm_receiver` retuned off-station.

- **The live radio check** (2026-11-29, recorded in
  `examples/sdr/FM_RECEIVER.md`): the capture was clean with the shifter in
  the graph, the station appeared at −150 kHz, and the receiver's DC offset
  stayed at 0 Hz, outside the station.
- **Audio quality is not yet compared:** reception was too weak that day;
  the comparison moved to 0.3.0 (maintainer, 2026-11-29).

## 1. Why

S7 can capture I/Q from an SDR, decimate it with `Resampler` (`output_rate_hz`
declares the decimated rate) and demodulate FM or AM. It cannot select a
channel that is not at the capture's centre:

- `examples/sdr/fm_receiver.s7diagram` tunes the radio's local oscillator
  exactly onto the station. The wanted signal therefore sits at 0 Hz, where a
  zero-IF receiver adds its DC offset and LO leakage. The usual practice is
  to tune off-channel and shift the wanted channel to 0 Hz digitally.
- One capture can carry several channels: two stations 200 kHz apart in a
  672 kS/s capture, for example. Each needs its own shift before its
  decimator.
- **Outside SDR:** coherent detection, single-sideband and I/Q teaching labs
  (SP14) need the same complex mixing.

A frequency shifter followed by a `Resampler` with `output_rate_hz` is the
standard digital down-converter: shift, low-pass, decimate.

## 2. Element

`FrequencyShifter`: y[n] = x[n] · e^{j(2π·shift·n/rate + phase)}.

| | |
| --- | --- |
| Module | `s7core`, category `signal_processing`; no device dependency, also useful outside SDR |
| Ports | `in` → `out`, complex: C32, C64, C128. A real signal is made complex first with `ReImToComplex` |
| `shift_hz` | Shift in Hz, default 0. A positive shift moves the spectrum up; to bring a channel at +150 kHz to 0 Hz, use −150 kHz. Must satisfy \|shift\| < rate/2 |
| `phase` | Initial phase in radians, default 0 |
| Rate | Rate-following: `adopt_rate` computes the oscillator increment for each run's rate, so the same diagram shifts by the same Hz at any rate. A shift that is not below half the rate is a validation error naming the element |
| State | Oscillator phase; zero-latency direct feedthrough |

Both parameters are ordinary Properties-dialog parameters. C128 accepts quoted
decimals for `shift_hz` and `phase` to retain binary128 precision when saving a
diagram.

### `ControlledFrequencyShifter`: the shift as a signal

Some diagrams set the shift from a signal: automatic frequency control,
sweeps, or tracking a drifting carrier. S7 input ports are not optional, so
this is a second element rather than an optional port. It follows the
`ControlledOscillator` precedent.

| | |
| --- | --- |
| Ports | `in` (complex signal), `shift_hz` (Hz) → `out`. The shift input is F64 for C32/C64 and F128 for C128. |
| `phase` | Initial phase in radians |
| Behavior | The shift is read every step. The phase stays continuous when the shift changes: the exact accumulator advances by each step's increment, and the rotator is recomputed only when the shift changes. A shift at or above half the rate faults the step (`std::domain_error`) instead of aliasing silently. |

## 3. Oscillator

- **Phase accumulator:** a 64-bit integer for C32 and C64, and a 128-bit
  integer for C128. With a word of *B* bits, the increment is
  round(shift/rate · 2ᴮ), modulo 2ᴮ. The calculation uses the rational rate
  and the oscillator's design precision.
  - The initial phase and increment are quantized to 2⁻ᴮ cycles. Increment
    accuracy also depends on rounding in the calculation of shift/rate.
  - The phase never drifts, because integer addition is exact; after 10⁹
  samples the phase is the same as after one long multiplication.
- **Per sample:** a complex rotator r ← r·w (one complex multiply), in
  `double` for C32/C64 or binary128 for C128. Every 1024 samples the rotator
  is recomputed with sine and cosine from the integer accumulator.
- **Output:** x·r computed in the oscillator's precision and rounded to the
  signal type.
- **Zero shift:** a shift of 0 with phase 0 passes samples through unchanged,
  bit for bit.

## 4. Verification (`s7core_frequency_shifter_smoke`, `s7radio_channel_select_smoke`)

All references are computed independently in the test:

1. **Exact samples:** a complex tone at f₀ in; every output sample equals
   x[n]·e^{j(2π·shift·n/rate + phase)}, computed in `long double` from the
   exact integer phase, within 1e-12. The test uses positive and negative
   shifts, a nonzero `phase`, and C32, C64 and C128.
2. **Spectrum:** the output tone is at f₀ + shift with unit amplitude
   (projection over whole periods), and the original frequency and the image
   at f₀ − shift are below −250 dB.
3. **Long run:** after 10⁸ samples at a shift with an exact rational
   relation to the rate, the phase error is below 1e-9 rad. Magnitude is
   preserved within 1e-12 throughout, including across the rotator resets.
4. **Rate following:** the same element, unchanged, shifts a tone by the same
   Hz at 336 kS/s and at 672 kS/s.
5. **Refusals:** \|shift\| ≥ rate/2 is refused with the element named, and
   real input types are refused. A zero shift passes samples through
   bit-identically.
6. **`ControlledFrequencyShifter`:**
   - A constant `shift_hz` input gives the same samples as `FrequencyShifter`.
   - A stepped shift keeps the phase continuous: the output equals the
     exact phase sum Σ 2π·shift[k]/rate, computed independently, within
     1e-12.
   - An out-of-range shift faults the step.
7. **Channel selection end to end, offline:**
   - A synthetic 672 kS/s capture holds two FM stations at −100 kHz and
     +100 kHz, each `FmModulator` with a different tone, shifted into place.
   - A `FrequencyShifter` (+100 kHz) feeds a `Resampler`
     (`output_rate_hz: 336000`) and an `FmDemodulator`.
   - The recovered message matches the selected station's tone (projection
     gain and frequency), and the other station's tone is attenuated by at
     least 60 dB, the Resampler's anti-aliasing stopband.
8. **Binary128 phase:** a C128 graph applies an initial phase of 2⁻⁷⁹ rad,
   shifts by 1/8 + 2⁻⁸⁰ Hz at 1 sample/s, and reverses the controlled shift
   after 1,536 samples. The test checks the phase through multiple resyncs
   against the small-angle sine approximation at whole periods.

### Results (2026-11-29)

- **Exact samples:** every sample for C32, C64 and C128, with shifts
  +1234 Hz, −7000 Hz and 0 and phases 0 and 0.75 rad, matches the exact
  rational phase.
  - The bound is the type's rounding plus the oscillator's resolution,
    2π·(n+2)·2⁻⁶⁵. That is about 1e-15 rad after 6,000 samples and shows up
    only in C128, which first failed a plain 1e-15 tolerance at sample 6,383.
  - A zero shift with zero phase is bit-exact.
- **Long run:** 10⁸ samples give a largest phase error of 1.6e-11 rad, which
  is the resolution limit 2π·10⁸·2⁻⁶⁵ ≈ 1.7e-11, and a magnitude error of
  6.5e-15.
- **Channel selection, offline:** station A's 1 kHz tone is recovered at
  0.499989 (0.5 sent), and station B's tone residue is 2.9e-8, 145 dB below.
- **Deliberate breakage:** never resetting the rotator fails the magnitude
  check, and a conjugated phasor fails the exact-sample check.

## 5. Examples and documentation

- **New offline example:** `examples/sdr/fm_channel_select.s7diagram` is the
  two-station capture of item 6. It runs in Studio and headlessly with no
  hardware: Live Spectrum shows both stations, a Scope shows the recovered
  tone, and its README gives the values to check.
- **`fm_receiver.s7diagram`:** retune the radio 150 kHz above the station
  (88.85 MHz), so that the station arrives at −150 kHz, and add
  `FrequencyShifter` (+150 kHz) before the decimating
  `Resampler`, so the station no longer sits on the receiver's DC. This
  needs an opt-in live check on the LibreSDR at `ip:analog.local` (receive
  only), with the result recorded in `FM_RECEIVER.md`.
- **Docs:** element information, the element guide's rate classification
  (rate-following), the SDR README, and this document turned into the
  specification.

## 6. Out of scope for 0.2.0

- **Multistage or CIC decimation** for large ratios (2.4 MS/s → 48 kHz).
  `Resampler` handles them in one stage at a higher cost per output sample.
- **Polyphase channelizers** (many channels at once) and shifting real
  signals, which would need a Hilbert transformer.

**Estimate:** about a day for both elements and their tests, and half a day
for the offline example and docs. The `fm_receiver` change adds a short live
session on the radio.

## 7. Decisions (maintainer, 2026-11-29)

| Choice | Decided |
| --- | --- |
| Where the elements live | `s7core`: generic complex DSP, available to labs and headless nodes |
| How the shift is set | Both: a parameter (`FrequencyShifter`) and a signal input (`ControlledFrequencyShifter`) |
| Oscillator | A 64-bit phase accumulator plus a rotator reset every 1024 samples |
| Examples | The offline two-station example, and `fm_receiver` retuned off-station with a live check on the LibreSDR |
