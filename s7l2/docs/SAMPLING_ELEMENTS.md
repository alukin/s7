# Quantizer and SampleHold

Two halves of an ideal converter as explicit graph elements in `s7core`
(added 2026-11-30). They follow published definitions; nothing here is an
S7-specific convention.

## Quantizer

A uniform quantizer with F32, F64 or F128 signal ports. It is stateless and
has direct feedthrough. With `"type": "F128"`, quote decimal values for
`step` and `full_scale` to preserve precision beyond F64.

| Characteristic | Index | Output | Note |
| --- | --- | --- | --- |
| `mid_tread` (default) | k = ⌊x/Δ + ½⌋ | y = kΔ | a level at zero; halves round up |
| `mid_rise` | k = ⌊x/Δ⌋ | y = (k + ½)Δ | no level at zero; smallest magnitude Δ/2 |

- **Sources:**
  - S. Spors, *Digital Signal Processing – Lecture notes featuring computational examples*,
    "Quantization: characteristic of a linear uniform quantizer"
    (https://github.com/spatialaudio/digital-signal-processing-lecture, CC-BY-4.0).
  - MathWorks, `uencode` (Signal Processing Toolbox; uniform encoding of ITU-T G.701),
    https://www.mathworks.com/help/signal/ref/uencode.html.
- **Step or word length:**
  - `step` gives Δ directly and an unbounded quantizer.
  - Otherwise `bits` (default 8) and `full_scale` (default 1) describe an
    ideal converter over [−full_scale, full_scale], like
    `uencode(x, bits, full_scale, "signed")`: Δ = 2·full_scale/2^bits, and the
    index k is clamped to [−2^(bits−1), 2^(bits−1)−1] (saturation).
  - A given `step` takes precedence.
- **Faults:** a non-finite input is an execution error; a step that is not
  finite and positive, or bits outside 1–32, is refused at creation.
- **Test:** `s7core_sampling_state_space_smoke` compares every sample with the
  characteristic above and with the MathWorks example
  `uencode(-2:0.5:2, 5, 2, "signed") = [-16 -12 -8 -4 0 4 8 12 15]`
  (times Δ = 0.125).

## SampleHold

Sample-and-hold, the zero-order hold of a converter
(https://en.wikipedia.org/wiki/Zero-order_hold), with F32, F64 or F128
ports. The `trigger` input is high when it is above `threshold` (default
0.5). In F128 mode, `threshold` and `initial_value` accept quoted decimals
at binary128 precision.

| Mode | Behavior |
| --- | --- |
| `rising_edge` (default) | the output takes `in` at a step where the trigger goes from low to high (it is low before the first step), and holds it |
| `track` | track-and-hold: the output follows `in` while the trigger is high, and holds the last value while it is low |

- **Initial output:** `initial_value` (default 0), until the first sample.
- **Timing:** direct feedthrough, so a sample taken at step n is visible at
  step n. The held value and the previous trigger level are private state: a
  retry after a fault is reported as inexact (ADR-029).
- **Sampling at a lower rate:** use the run's rate for the continuous side,
  and a `PulseGenerator` or a `Comparator` for the trigger. The held output
  is the reconstructed staircase.
- **Test:** `s7core_sampling_state_space_smoke` checks both modes sample by
  sample against this definition.
