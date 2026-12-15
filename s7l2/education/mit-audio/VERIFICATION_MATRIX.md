# MIT Audio — independent numerical and real-time verification

**AU01 has a verified PCM16 WAV round trip. AU02 has an offline duplex regression and finite PortAudio device checks. Analog latency and student qualification remain open.**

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
| AU02 | Offline identity and delay passed. The buffered native PipeWire BOMGE profile completed two five-minute analog loopbacks, at 30.48 ms under normal load and 28.31 ms under CPU stress. | Sustained under-10-ms target, student workflow and candidate evidence open. |
| AU01 | PCM16 identity and offscreen stereo spectrum passed. Standalone BOMGE playback and separate analog capture verified both channels and 48,000 frames between markers. Listener confirmed clean, audible MP3-Audio playback at −24 dBFS. | Candidate and remaining student checks open. |
| AU03 | Three-band tone EQ and Studio edit/resume/rerun verified. Fixed gains and a graph-driven mid-band change from −9 to +3 dB matched file replay of the BOMGE input and held analog timing. | Interactive gain changes and their audible transients remain open. |
| AU04 | Offline 480-sample echo and dry bypass passed. Studio edit and rerun matched both references. A finite BOMGE echo run matched file replay and held analog timing. | Candidate evidence open. |
| AU07 | Gate, compressor and sample-peak limiter verified at 48 kHz, including Studio edits. At bench-adjusted thresholds all three BOMGE renders matched file replay and held analog timing. | Candidate evidence open. |
| AU06 | Hard and tanh clipping verified sample by sample in files, native Studio, fake duplex and the buffered BOMGE analog cable loop at 48 kHz under normal and stressed load. The offline 4× hard clip also matches an independent oracle and a twice-folded prediction. The maintainer accepted the live guitar check. | Repeat the base-rate and 4× offline regressions on the candidate. |
| AU05 | Stereo comb/all-pass impulse and decay verified in files, native Studio and fake duplex. A finite BOMGE reverb run matched file replay and held analog timing. | Candidate evidence open. |
| AU08 | Modulated chorus and feedback flanger verified with file, native Studio and fake duplex runs. Both BOMGE effect outputs matched file replay and held analog timing. | Candidate evidence open. |
| AU09 | Tremolo sidebands and vibrato pitch verified in finite files, Studio and fake duplex. Both BOMGE effect outputs matched file replay and held analog timing. Vibrato passed on retry after a server xrun at startup. | Candidate evidence open. |
| AU10 | Linear resampling and short-time overlap-add checked with tones, chirps and transients in files, Studio and fake duplex | Physical audio and candidate qualification open |
| AU11 | Direct and overlap-save file renders checked against direct convolution and quadratic DFT | Optional live and release-candidate qualification open |
| AU12 | Drive, tone and echo verified in files, native Studio and simulated duplex. The BOMGE bypass, tone, echo and combined profiles passed normal and stressed analog runs at `256:512`. The drive-only route passed both loads at `512:1024` after server xruns at the smaller profile. The maintainer accepted the live guitar check. | Repeat the graph and effect regressions on the candidate. |

[BOMGE measurements and settings](../../docs/performance/bomge_audio_2026-12-14.json).

Log exact code commit, test command, machine/toolchain, tested backend,
device, buffer size, effective sample rate, fixture, expected result,
measured result, failure case and operator approval for each promotion.
**Do not mark any AU lab qualified until both required tests and evidence
exist.** This course is designed to expose S7 runtime defects, not hide them.

## AU01 offline evidence

The [identity diagram](AU01/identity.s7diagram) connects both channels of a
48 kHz [stereo WAV](AU01/stereo.wav) directly to a WAV sink. The fixture
contains the 17 signed sample pairs in the [AU02 reference](AU02/stereo.pcm16.txt).
Relative file paths resolve in the executing process’s working directory.
Studio runs a saved diagram in the diagram's own folder.

From the s7l2 directory, run the headless regression with Python 3 available.

```sh
cmake --build build --target s7runtime
ctest --test-dir build -R '^s7io_wav_identity$' --output-on-failure
```

An offscreen Studio run with the diagram’s saved settings completed all 17
steps and produced a byte-for-byte copy of the input WAV.

The CLI test decodes the result independently with Python and compares every
frame in channel order. It also exercises mono input, a full block plus a
partial block, truncated files, premature EOF, and validation without file I/O.

### AU01 spectrum and standalone playback checks

At 48 kHz, an 8192-frame stereo PCM16 WAV contained a 562.5 Hz sine at
−18 dBFS on the left and a 937.5 Hz sine at −24 dBFS on the right.
Each channel passed through a normalized I16-to-F64 Convert into its own
Studio LiveSpectrum observer. With a 4096-sample periodic Hann window, the
offscreen viewers reported −18.000015 and −23.999914 dBFS at the expected
frequencies. An independent NumPy FFT on the quantized WAV samples agreed
within 0.000001 dB.

Originally, stopping a queued device discarded the last three frames of a
17-frame stereo run. The regression now checks all 17 frames in order with
seven-frame blocks and short writes. It also checks native drain errors.
The PortAudio and PipeWire adapter tests exercise the final callback and
its zero padding. In a separate offscreen Studio run, a private 48 kHz
PipeWire sink monitor captured a 4113-frame stereo PCM16 WAV byte for byte,
including all 17 frames after the last full 256-frame block. A silent
17-frame run also completed on the physical MP3-Audio PipeWire route.

The same private sink exposed two failures in PortAudio 19.7. ALSA
reported completion after only 3072 frames reached the monitor. JACK
reported an xrun on its first callback and produced silence. After correcting
standalone completion timing for ALSA and handling JACK’s initial xrun,
both routes delivered the entire 4113-frame WAV exactly once, including
the final 17 distinct stereo frames. Studio ran offscreen at 48 kHz with
1024-frame I/O blocks. The monitor comparison used the interleaved PCM16
payload, so it also checks digital channel order.

The Studio playback run directed 158417 stereo PCM16 frames to MP3-Audio
Pro through native PipeWire at 48 kHz. The listening sequence used two
successive −30 dBFS tones, left then right, with fades and trailing silence.
On replay at −24 dBFS, PipeWire linked S7 left and right to MP3-Audio
AUX0 and AUX1, respectively. The listener reported clean, audible sound.
Trailing silence makes this listening check insensitive to loss of the final
queued frames.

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
evidence covers digital sample mapping. AU01 covers WAV decoding. Analog latency still requires a physical loopback measurement.

The PortAudio callback test runs the same stereo samples with device
callbacks of 2, 3 and 4 frames. It checks the startup silence, both
channels, final padding, bounded drain and underrun reporting. The
[device checks](../../docs/HARDWARE_IO_LIVE_TESTS.md#au02-portaudio-duplex-device-checks)
record host-reported latencies separately from the analog measurement.

## AU03 offline tone EQ

The [saved tone EQ](AU03/tone_eq.s7diagram) reads a mono PCM16 impulse
pair at 48 kHz. The 100 Hz low shelf boosts by 6 dB, the 1.6 kHz peak
cuts by 9 dB, and the 12 kHz high shelf boosts by 3 dB. The 400 Hz and
6 kHz bands are flat. Both output channels carry the filtered signal at
quarter gain. For a Studio run, use the AU03 directory as the working
directory so the source can find the fixture.

Run `ctest --test-dir build-release -R '^s7io_wav_tone_eq$' --output-on-failure`
after building s7runtime. The test independently evaluates each active
section from zero state and compares all 1,024 stereo frames after PCM16
rounding. Input impulses at frames 0 and 511 have opposite signs and
different amplitudes. Their timing exercises the response across WAV
buffer boundaries and the silent input following the second impulse.

The Studio Qt regression `educationAudioToneEq` opens the saved diagram
and its [Filtered output scope](AU03/README.md), pauses at startup, and
uses the parameter editor to change the 1.6 kHz band from −9 dB to +6 dB.
On resume, both channels match the original reference across all 1,024
frames. A fresh run matches the edited reference across all frames.
The scope contains 1,024 full-scale amplitude readings on each run. Its
first sample rounds to PCM16 code 4,671 before the edit takes effect and
5,439 afterward. The saved duration is 0.021333334 seconds, rounded up to
the next nanosecond so Studio's whole-step calculation includes frame 1,024.

## AU04 feedback echo

The [saved echo diagram](AU04/echo.s7diagram) reads an original mono
48 kHz PCM16 fixture with a single impulse of 16,384 at frame zero.
The headless regression compares all 1,920 frames of both output channels
to an analytical impulse train. At feedback 0.5 the only nonzero frame
indices are 0, 480, 960 and 1,440. With zero feedback only frames 0 and
480 remain. With the wet gain at zero only the dry impulse remains.

Run `ctest --test-dir build-release -R '^s7io_wav_echo$' --output-on-failure`
after building s7runtime. The [lab guide](AU04/README.md) explains how
to inspect the echo amplitudes and spacing in Studio.

The Studio Qt regression `educationAudioEcho` runs the saved diagram,
edits the feedback factor from 0.5 to zero through F4, and runs again.
Both runs matched the reference at all 1,920 scope timestamps and on both
PCM16 WAV channels. The AU03 Studio workflow also passed in the same session.

## AU07 offline noise gate

The [gate diagram](AU07/noise_gate.s7diagram) applies instantaneous attack,
exponential peak release and a hysteretic gain to a 1 kHz stepped square tone.
Run `ctest --test-dir build-release -R '^s7io_wav_noise_gate$' --output-on-failure`
after building s7runtime. The regression checks the fixture and both exported
PCM16 channels at every frame against independently calculated threshold crossings.

The Studio workflow `educationAudioNoiseGate` follows the [lab guide](AU07/README.md)
and changes the release multiplier from 0.99 to 0.995 through the parameter editor.
Both runs opened at frame 480. The first closed frame moved from 1,097 to 1,236.
All 1,440 scope timestamps, envelope, gain and gated signal samples agreed with
the analytical response within 1e-12, and the exported PCM16 samples matched exactly.

## AU07 offline compressor

The [compressor diagram](AU07/compressor.s7diagram) uses a peak envelope with
separate attack and release coefficients and a 0.125 full-scale threshold.
Run `ctest --test-dir build-release -R '^s7io_wav_compressor$' --output-on-failure`
after building s7runtime. An independent dB-domain reference checks every
PCM16 frame against both channels at 4:1, 2:1 and 1:1. The unity-ratio run
preserves the original stepped tone sample for sample.

The Studio workflow `educationAudioCompressor` edits the gain exponent and
reruns at 2:1. Across both runs, all 1,440 envelope, gain and output readings
and their timestamps matched the closed-form response within 1e-12. Both WAV
channels matched the dB-domain reference exactly. Gain reduction began on
frame 482, and unity gain returned on frame 1,083.

## AU07 offline sample-peak limiter

The [limiter diagram](AU07/limiter.s7diagram) applies instantaneous attack and
a 0.99 peak-release multiplier. Run
`ctest --test-dir build-release -R '^s7io_wav_limiter$' --output-on-failure`
after building s7runtime. The reference tracks gain directly in PCM units and
compares every sample on both output channels. The stepped-tone runs exercise
ceilings of 0.25 and 0.125 full scale. A separate input includes silence,
a startup peak, an exact-ceiling sample, adjacent opposite-polarity full-scale
samples across a WAV buffer boundary, and a final-frame peak.

The Studio workflow `educationAudioLimiter` changes the ceiling through F4.
At 0.25 and 0.125 full scale, the first loud sample was limited immediately.
The gain recovered to one at frames 1,028 and 1,097 respectively. All 1,440
scope timestamps and envelope, gain and output values matched the analytical
response within 1e-12. Both exported channels matched the reference exactly.

## AU06 · Hard and soft clipping

The [overdrive lab](AU06/README.md) drives a 1,320 Hz PCM16 tone at half of full scale into a hard clip at ±1 (left) and a tanh soft clip (right). Run `ctest --test-dir build -R '^(s7io_audio_overdrive|s7audio_overdrive_duplex)$' --output-on-failure` after building s7runtime and s7audio_duplex_smoke. Five profiles matched every sample of both 12,000-frame channels: drive 4, 1 and 16, a 0.25 bias and a 1.5 output level. The tanh channel matched within final rounding, and the hard clip matched exactly.

The verifier compares each harmonic with the continuous waveform's Fourier series, after folding every harmonic to its 48 kHz bin, within 2×10⁻⁵ of full scale. For the hard clip it also uses the closed form. At drive 4 the hard clip's third and fifth harmonics were −12.9 and −26.9 dB, and its aliases −43.5 dB in total, as predicted. The 37th harmonic folded to 840 Hz at −64.0 dB. The tanh channel's aliases stayed below the PCM noise floor until drive 16, where they reached −37.8 dB. A 0.25 bias produced second harmonics of −18.9 and −20.9 dB. At level 1.5 the output converter clipped 18,240 channel samples, and its `fault` setting stopped the run with "value out of range". Three seeded multi-tone inputs followed the waveshaper formula at every sample. The saved and biased profiles matched the fake duplex device at three capture chunk sizes.

The Studio workflow `educationAudioOverdrive` runs the saved profile, changes the drive to 16 through F4, and saves, reopens and reruns. Both scope traces matched the formula within 1e-12 at all 12,000 samples, and the exported WAV passed the verifier. `oversampled.s7diagram` runs the same hard clip at 48 kHz (left) and at 192 kHz between Resamplers (right): sample-and-hold up, an 8th-order Butterworth anti-imaging low-pass at 20 kHz, and a 100 dB anti-aliasing filter down. It needs ADR-033, which divides a rate round trip into domains by depth. The verifier recomputes the right channel with its own Butterworth and Kaiser designs; every code matched within 0.5001. Against the continuous waveform folded at 192 kHz, filtered and folded at 48 kHz, harmonics matched within 3×10⁻⁵ FS, the 840 Hz bin within 10⁻⁵ and the alias total within 0.5 dB:

| Profile | 48 kHz aliases | 192 kHz aliases (predicted) | 840 Hz (predicted) |
| --- | --- | --- | --- |
| Drive 4 | −43.5 dB | −71.7 (−71.8) dB | −113.1 (−112.1) dB |
| Drive 16 | −32.0 dB | −58.7 (−58.7) dB | −89.0 (−88.9) dB |
| Drive 4, bias 0.25 | −43.3 dB | −72.2 (−72.2) dB | −108.7 (−108.7) dB |

A seeded multi-tone input matched sample by sample too. A run with a 6th-order filter in the diagram failed the 8th-order oracle at sample 14, as it should. The same Studio workflow then opens the oversampled diagram, runs it, passes its WAV through the verifier and checks that the Scope's 192 kHz trace equals the WAV codes within rounding. The 4× variant stays offline because hardware runs refuse a domain faster than capture. The maintainer accepted the [base-rate live guitar check](../../docs/HARDWARE_IO_LIVE_TESTS.md#bomge-live-guitar-acceptance-2026-12-15).

## AU05 · Parallel combs and all-pass reverberation

The [saved lab](AU05/README.md) exercised five bounded 48 kHz profiles, each with 9,600 stereo frames. Every PCM sample matched the independent convolution within final rounding. Comb A's measured gain per round trip gave 74.537 ms to fall 60 dB at gain 0.75 and 15.468 ms at gain 0.25. The finite diffused/undiffused wet energy ratios were 1.000000 and 0.999987. Signed overlapping impulses and nonzero delay history verified feedback polarity and initial state. Unstable feedback at 1.125 produced 289 clipped channel samples in a file-only run.

Native Studio checked both wet traces and the rendered stereo WAV before and after saving and reopening the gain edit. The relocated native runtime/SDK reproduced all five renders. The fake duplex comparison ran the same DSP graph for the saved and signed inputs, checked all 9,600 delivered and drained frames across three chunk sizes, and matched the offline render exactly. Physical duplex performance and candidate qualification remain open.

## AU08 · Modulated fractional delay

The [chorus and flanger lab](AU08/README.md) checks a long moving chorus tap and a short feedback flanger at 48 kHz. All 12,000 stereo frames in each of eight successful profiles matched absolute-index interpolation and the explicit feedback recurrence within final PCM rounding. The ninth profile rejected an out-of-range delay. The fractional impulse split 3:1 at samples 24 and 25. A 333⅓ Hz tone measured 6,928 peak PCM codes at delay 24 and zero at delay 72. A 1 kHz tone canceled at delay 24. An abrupt 24-to-72 sample switch produced a 3,199-code discontinuity.

Native Studio checked both LFO traces and output files before and after reopening the fixed-delay edit. A relocated native runtime/SDK reproduced the file checks. The saved and polarity-inverted profiles matched the fake duplex device at all three capture chunk sizes, including the final drained sample. Physical sound-card performance and release-candidate qualification remain open.

## AU09 · Tremolo and vibrato

The [saved graph](AU09/README.md) uses one oscillator to control gain on the left and fractional sample delay on the right. Seven successful profiles matched every sample of both 12,000-frame PCM renders within final rounding. At 4 Hz, the 1 kHz carrier acquired tremolo sidebands at 996 and 1,004 Hz with 1,536 codes peak each. The right channel's rising zero crossings gave a pitch range of 974.876–1,025.137 Hz. At 8 Hz the sideband spacing doubled and pitch ranged from 949.763 to 1,050.269 Hz. Negative starting phase, reduced depths and independent zero-depth controls passed. The eighth case rejected a negative delay.

Native Studio checked both control traces and both rendered channels before and after reopening the 8 Hz edit. The relocated native runtime/SDK reproduced the file results. The saved, fast and negative-phase runs matched all drained samples of the fake stereo duplex device at three capture chunk sizes. Physical performance and release-candidate qualification remain open.

## AU10 · Pitch shifting and time stretching

The [saved lab](AU10/README.md) compared causal delayed reads with independent whole-record resampling and triangular frame synthesis. Seven successful profiles matched all 12,000 stereo samples within PCM rounding. The linear path measured 750 Hz at double duration. Overlap-add retained the 1,500 Hz tone at double duration or shifted it to 2,250 Hz at either double or original duration. Compressing marker spacing from 20 to 16 ms preserved the 1,500 Hz granular tone while resampling raised it to 1,875 Hz. Playback chirp frequency error stayed below 0.86 Hz in the measured interior.

The saved granular impulse occupied a 193-sample span, falling to 65 samples with a shorter hop. An incompatible hop produced cancellation at equal-weight crossovers. Identity reproduced both delayed channels exactly. A forward read without sufficient buffered input faulted the graph. Native Studio verified the saved and reopened pitch edit. A relocated native installation reproduced the file checks. Three fake duplex chunk sizes reproduced the stretch, pitch-edited and compression renders through final drain. Physical and release-candidate qualification remain open.

## AU11 · FFT block convolution

The [AU11 lab](AU11/README.md) records 960 stereo PCM samples at 48 kHz. The saved eight-sample block adds seven ticks of delay. The four-sample block adds three. Both filters cancel the steady 6 kHz tone. The final signed impulse retains its complete tail. A nine-tap asymmetric filter spans multiple seven-sample blocks, and a single-sample block exercises zero added delay. The direct reference bounds every PCM error to half a count. The SDK smoke test retries every tick with a changed input, including ticks that run a transform.

Native Studio opened the saved graph, changed the block size from eight to four, saved and reopened the edit, and verified the strobe on every tick and both impulse arrivals. Native Linux verification used the out-of-tree spectral SDK fixture and a relocated runtime/plugin install. Physical device latency, sustained load and release-candidate packaging remain open.

## AU12 · Guitar pedalboard

The [lab and timing report](AU12/README.md) records the bypass, individual and combined routes, fractional wet/dry mix and a synthetic control sweep in the test fixture. The independent reference checks 4,800 stereo PCM frames per profile. A complete bypass is bit-exact. Studio saved and reopened the master bypass edit and verified the output file against the same reference.

The fixture exercised three short capture chunk sizes and three worker periods. An injected two-period worker stall missed its service budget, an injected playback underflow returned terminal status, and cancellation closed both streams. The PortAudio graph passes offline profile validation. The [BOMGE bench](../../docs/HARDWARE_IO_LIVE_TESTS.md#bomge-buffered-pipewire-profile-2026-12-14) provides measured latency and load evidence, and the maintainer accepted the separate [live guitar check](../../docs/HARDWARE_IO_LIVE_TESTS.md#bomge-live-guitar-acceptance-2026-12-15).
