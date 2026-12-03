# MIT Audio — independent numerical and real-time verification

**AU02 has an offline duplex regression and finite PortAudio device checks. Analog latency and student qualification remain open.**

All qualification follows the shared [LAB_STANDARD](../LAB_STANDARD.md).
A saved graph is the object under test, not a hand-coded substitute.
For relevant labs maintain *separate* dimensions:

- **Numerical**: exact saved S7 graph versus analytical/direct-recursion
  reference with specified rate, initial states and phase conventions.
- **File**: known reference PCM/WAV samples, boundary/tail/error handling,
  sample indices and channels. No external audio devices.
- **Live functional**: graph executes through explicitly opened real
  audio input/output; underrun/overrun/stop and device changes tested.
- **Live latency**: independent physical analog measurement with
  repeated trials and stated uncertainty. A virtual sink or callback
  completion timestamp does not establish this quantity.
- **Student/UI**: Studio load -> run -> inspect -> edit -> rerun
  with correct axes, units and sample mapping, plus packaging links.

## Verification gates

| Gate | Independent evidence required | Required negative control |
| --- | --- | --- |
| A0 | Exact MIT 6.341 reference and separate S7-original effect objective; fixture rights | Unsupported exact-assignment or redistributed audio claim |
| A1 | Saved diagram loads with actual production elements, types, rate, state and valid causality | Incorrect channel mapping, invalid cycle, incompatible rates |
| A2 | Headless output matches independent closed form or direct recurrence, including early/late/tail | Delay off by one, wrong sample format, wrong gain/phase |
| A3 | WAV and recorded PCM replay is exact under declared conversion/normalization | EOF, truncated header, stereo inversion, clip, unpresented tail |
| A4 | Full-duplex fake backend confirms input frame -> processed frame -> output mapping, and no hidden resampling | Clock mismatch, short callback, worker stall, failure rollback |
| A5 | Physical full-duplex confirms explicit input/output device, negotiated rate, complete counters | Missing interface, disconnect, overflow, underrun, interrupted startup |
| A6 | Physical analog loopback reports median, p95, p99, peak observed lag, uncertainty, repeated trials, buffers and baseline | Mislabel software timestamp as ADC/DAC; hidden lag spikes/dropouts |
| A7 | Studio view and effect controls yield measured expected output and stable state | Stale scope data, inverted axes, unsafe parameter jump |
| A8 | Offline and live processing of equivalent captured samples match within justified accuracy | Split blocks, varying block length, buffer wraparound |
| A9 | Release artifact contains documents/diagrams/test fixtures with working paths; normal CI never opens audio | Missing plugin, binary fixture or activation guard |

## Important quantities and definitions

At 48 kHz, one 64-frame buffer lasts 1.333 ms; 128-frame buffer
2.667 ms; 256-frame buffer 5.333 ms. These are nominal durations,
**not end-to-end latency promises**.

**Physical input-to-output lag** must be obtained from input and output
analog signal observations with a shared reference/correlation or a
documented equivalent; record source and device calibration uncertainty,
host/driver/buffer settings and repeat measurements. Separate:
graph processing time, queue residence, interface/OS delay and
physical propagation/acquisition/presentation.

For streaming, preserve frame sequence and continuity, and report
actual vs accepted and delivered/presented values separately. A sound
driver's callback timestamp is not automatically a calibrated audio
converter timestamp. Record xrun and emergency-output counts, not merely
the number of frames accepted by the S7 graph.

For effect mathematics specify filter state convention, output sample
time, allpass/comb stability domain, fractional-delay interpolation,
clipping curve/normalization and dB reference. For stochastic sound
or perceptual comparisons use blinded/seeded trials only when a
meaningful quantitative claim needs them; subjective sound quality
does not replace objective correctness.

## Initial qualification ledger

| Labs | Status | Initial qualified milestone |
| --- | --- | --- |
| AU02 | Offline identity and delay passed. PortAudio duplex device checks passed | Analog identity loopback, latency and student workflow open |
| AU01 | Proposed | Exact synthetic WAV read/write, dry run and output drain |
| AU03, AU04, AU06, AU07 | Proposed | Independent DSP recurrences and safe live variants |
| AU05, AU08–AU11 | Proposed | Reference interpolation, time-varying state, feedback and frame tests |
| AU12 | Proposed | Combined pedalboard and cross-backend load/latency report |

Log exact code commit, test command, machine/toolchain, tested backend,
device, buffer size, effective sample rate, fixture, expected result,
measured result, failure case and operator approval for each promotion.
**Do not mark any AU lab qualified until both required tests and evidence
exist.** This course is designed to expose S7 runtime defects, not hide them.

## AU02 offline evidence

Build and run the saved-diagram regression from the s7l2 directory.

```sh
cmake --build build --target s7audio_duplex_smoke
ctest --test-dir build -R '^s7audio_duplex_smoke$' --output-on-failure
```

The [identity diagram](AU02/identity.s7diagram) wires both signed 16-bit
input channels directly to playback. The [delay diagram](AU02/delay.s7diagram)
adds one zero-initialized Delay per channel. Both use an explicitly selected
test provider at 48 kHz. Each line of the [PCM fixture](AU02/stereo.pcm16.txt)
contains one left/right sample pair. The final silent input frame exposes
the last nonzero pair in the delay output. Identity has zero model delay,
and Delay has one sample of model delay (about 20.83 µs).

The runner processes the same 17 frames with read limits of 1, 4 and 7
and a write limit of 2. The fixture checks the drained frames on both
channels against the input and its exact one-sample shift. Additional
cases exercise mismatched clock and negotiated rate, a partial disconnect,
a short write with underrun, cancellation and an expired drain. This
evidence covers digital sample mapping. Analog latency and WAV decoding
require separate tests.

The PortAudio callback test runs the same stereo samples with device
callbacks of 2, 3 and 4 frames. It checks the startup silence, both
channels, final padding, bounded drain and underrun reporting. The
[device checks](../../docs/HARDWARE_IO_LIVE_TESTS.md#au02-portaudio-duplex-device-checks)
record host-reported latencies separately from the analog measurement.
