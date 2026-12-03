# MIT SDR curriculum — verification and qualification matrix

**Planning record: 2026-11-20. No SDR lab is qualified by the existence of
this document.** The base is [S7 LAB_STANDARD](../LAB_STANDARD.md).
Use one row per lab ID; preserve previously observed failures and distinguish
machine-independent numeric facts from physical device evidence.

## Inherited status vocabulary

`proposed`, `source-reviewed`, `diagram-ready`,
`headless-verified`, `studio-verified`, `release-qualified`,
`blocked`, `deferred`. These apply to a named, pinned code revision.
**RF-qualified** is an independent dimension, **not** a synonym for
`release-qualified`; an offline teaching lab may be release-qualified
without any radio.

## Mandatory verification gates

| Gate | Tested object / acceptable evidence | Failures to exercise |
| --- | --- | --- |
| V0 Source | Exact MIT link, course term/lecture/topic, licence/provenance, diagram ownership; no invented reproduction claims | Invalid resource, copied exercise, missing dataset licence |
| V1 Static model | Saved diagram loads in production loader; explicit complex type, rate, delay/state/initial condition and parameter constraints | Invalid type, wrong rate, illegal graph cycles, invalid device selector |
| V2 Deterministic reference | Headless *saved S7 graph* outputs vs independently implemented equation, short direct DFT or separate reference receiver; exact early and late samples | Conjugate/IQ sign inversion, off-by-one delay, wrong FFT normalization, rate boundary |
| V3 Statistical | Seeded repeated AWGN trials; exact SNR/Eb/N0 conventions, BER/SER and confidence intervals against theory | Underpowered sample count, correlated seeds, incorrect bit/symbol alignment |
| V4 Viewer | Real Studio open -> run -> named scope/constellation/spectrogram -> edit -> rerun -> reopen, checked display values/axes/units/window normalization; packaged links | Wrong channel label, time origin, frequency direction, PSD unit or stale frame |
| V5 Recorded I/Q | Fixture SHA/licence/metadata; identical chain compares with simulation; clip/gap conditions handled; no hidden sample drop | Gaps, truncation, device format mismatch, incorrect timestamp epoch |
| V6 RX | Device/driver/settings readback, bounded real capture, controlled known signal, statistics and continuity/error reporting | Timeout, device removal, rate readback mismatch, gain surprises |
| V7 Coax TX/RX | Operator-authorized calibrated attenuator chain; finite TX; independent measurement; safe cancellation, power/duration limits | TX/radio fault, partial output, unexpected RX clipping, unsafe fixture abort |
| V8 OTA (optional) | Legal radio profile and operator approval, measured emissions & conditions, repeatable receiver result | Unexpected occupancy, out-of-envelope power/bandwidth; immediate safe stop |
| V9 Advanced clocks | Known synthetic offsets; qualified hardware time provenance; independent drift/phase/latency estimates with uncertainty | Lost coherent reference, software arrival mislabelled UTC, burst/sample gaps |
| V10 Packaging | Relocated source and release artifact, links/assets, default tests don't access hardware, RF opt-in clearly indicated | Missing plugin/dataset, installation path, unintentional TX |

A gate is not closed by GUI screenshots, RF observations alone, passing a
mock-driver test alone, or promises from an AI assistant. Record exact
command, commit SHA, host/driver, observed metrics, tolerance rationale and
result. The verifier must inspect a real display where UI validity is
claimed, not assume numerically recorded samples match rendering.

## Current curriculum qualification ledger

| Batch | Lab IDs | Status | Next independently checkable milestone |
| --- | --- | --- | --- |
| A: I/Q and RF fundamentals | SDR01–SDR07 | Seven saved labs exercised headlessly and in Studio on Fedora 45 | Qualify advertised RX modes and repeat on pinned release packages |
| B: Waveforms/detectors | SDR08–SDR15 | SDR08–SDR15 exercised headlessly and in native Studio, including matched-filter timing and aligned BER/SER counters | Operator-qualified CABLE profiles and release-candidate tests |
| C: Synchronization and OFDM | SDR16–SDR21 | SDR16–SDR21 synchronization, channel estimation, equalization and pilot-aided OFDM exercised headlessly and in native Studio | Physical and release-candidate qualification |
| D: Physical receiver and advanced bench | SDR22–SDR24 | Finite link, DF17 decoding and independent clock comparison verified offline and in native Studio | Calibrated cable measurements, independent RF recordings, live RX and measured two-radio timing |

There are **24 planned lab IDs**, and **zero new qualified SDR diagrams**
as of creation. Existing MIT-EE and generic hardware examples are
implementation references only. Update the ledger by lab when real tests
are committed; include failure status or explicit blocked reasons.
No automatic addition to S7 0.2.0 release gates.

## Numerical measurement conventions to freeze

- Complex baseband: `z[n] = I[n] + j Q[n]`; define spectrum sign, LO
  offset, bin order and sample time `n / f_s`; include IQ inversion
  negative controls.
- Frequencies in Hz/rad/sample, gains as dB amplitude/power with the
  correct factor 20/10; sample rate readback distinct from requested.
- FFT/window coherent gain, ENBW, one-/two-sided PSD and dBFS calibration.
  For complex baseband, a two-sided spectrum is the natural baseline.
- Convolution and RRC filter latency: exact tap indexing and group
  delay, boundary initial state and tail/padding policy.
- QAM normalization: symbol energy, average bit energy, Gray mapping and
  exact bit order; distinguish EVM, SER and BER. `Eb/N0` measured at
  explicitly chosen reference point and noise bandwidth.
- PLL/Costas/FLL: gain normalization, loop state, pull-in/capture range,
  frequency/phase offset, slips and residual-error metric.
- Frame synchronization: exact finite preamble, codebook, threshold,
  false-alarm criterion and metadata for fragments.
- ADS-B: distinguish 56/112-bit messages, valid preamble/pulse spacing and
  appropriate CRC/parity logic for the selected message type; compare
  against independently generated and published *permitted* vectors.
  Receiving a visible burst is not proof of decoding.
- Coherence: distinguish common signal, relative phase at RF inputs,
  sample clocks, timestamp provenance and network time. Drift estimates
  require an uncertainty statement and reference method.

## Capability work is part of the code verification program

A missing or incorrect feature discovered while implementing a lab is a
**documented S7 defect or supported-feature gap**, not a reason to adjust
the expected physics or silently weaken the lab. Reproduce it in the smallest
unit/integration test, define invariants and acceptance, implement the
capability, then rerun affected saved labs and their negative cases.
Treat changes to scheduler, rate propagation, state ownership,
multi-boundary hardware activation or network timing as architectural
changes requiring maintainer review and independent regression tests.

See [IMPLEMENTATION_PLAN.md](IMPLEMENTATION_PLAN.md) for ordered work.

## Phase A capability audit on Fedora 45

At `56e3ca4`, the command below passed 17 core, hardware, audio and SDR
regressions. The Soapy and PortAudio smoke tests provide backend coverage.
Physical RF performance and analog latency require separate measurements.

```sh
ctest --test-dir build-release -R '^s7(hardware|audio|sdr|core_(smoke|causal_order_smoke))' --output-on-failure -j4
```

| Capability | Implemented path and current limit |
| --- | --- |
| Offline I/Q | [RecordedSource and RecordingSink](../../s7io/include/s7/recorded_source.hpp) support complex recordings and contiguous zero-based indices. A replay rate mismatch or non-finite component raises an error. A stereo PCM fixture can also carry I and Q with explicit conversion. |
| Sample processing | [FrequencyShifter](../../s7core/include/s7/frequency_shifter.hpp) rotates one complex sample per step from a rate-bound oscillator. [Resampler](../../s7core/include/s7/resampler.hpp) provides rate conversion. Each lab still needs its own transient, sign or alias checks. |
| Physical input | The [Soapy adapter](../../s7sdr/src/soapy.cpp) is behind the [hardware runner](../../s7hardware/include/s7/hardware.hpp). Its stream descriptor and transfer report carry negotiated settings and timestamp evidence when available. A WAV fixture carries sample order and nominal rate only. |
| Observation | [LiveSpectrum](../../s7studio/src/analysis/live_spectrum.hpp) supports signed complex spectra with amplitude in dBFS. Power spectral density needs window-energy and bandwidth normalization in addition to that amplitude calculation. |

## SDR01 · Signed frequency and conjugation

The [saved rotation diagram](SDR01/iq_rotation.s7diagram) and its
[guide and fixture hash](SDR01/README.md) exercise SIM and I/Q replay at
48 kHz. On Fedora 45, `s7io_sdr_iq_rotation` compared all 768 output
pairs with direct complex multiplication. A separate DFT found peaks at
+9 kHz and −3 kHz after reversing Q. The Studio workflow
`educationSdrSpectrum:SDR01` opened the actual signed spectrum and edited
Q polarity. Both 512-bin plots and their PCM exports agreed with the
predictions. The nominal peak was −12.0412 dBFS, with a 0.001 dB tolerance.
Run the two checks with
`ctest --test-dir build-release -R 's7io_sdr_iq_rotation|s7studio_gui_education_media' --output-on-failure`.
Controlled RF reception and relocated package checks remain open.

## SDR02 · Sampling and aliasing

The [two saved acquisition profiles](SDR02/README.md) sample the same
synthetic 18 kHz carrier at 48 kHz and 24 kHz. The headless test
`s7io_sdr_sampling` verifies all 768 complex PCM pairs for each rate with
the −3 kHz mixer enabled and again at zero shift. The phase advance of
the exported samples independently gives +15 and −9 kHz with the mixer,
and +18 and −6 kHz with zero shift, within 0.02 Hz of each prediction.

The `educationSdrSpectrum:SDR02-high` and `SDR02-low` Studio cases
opened the signed spectrum, ran each saved profile, edited the mixer
to zero and verified the new peak and the exported PCM pairs on rerun.
The displayed bin widths were 93.75 and 46.875 Hz respectively.
Run `ctest --test-dir build-release -R 's7io_sdr_|s7studio_gui_education_media' --output-on-failure`.

## SDR03 · Windowed PSD and signed waterfall

The [saved periodogram and replay fixture](SDR03/periodogram.s7diagram) use
the installed-SDK s7spectral plugin. An independent direct DFT constructs
the two-tone input analytically, applies the periodic Hann window, and
checks all 64 bins of each of 128 published rows. Both runs matched within
3 ppm of each expected density plus 2e-13 FS²/Hz. Integrating the bins
recovered 0.250242584 FS² within 2e-7 FS².

On Fedora 45, Studio opened the waterfall and edited the declared sample
rate from 64 to 128 kHz. The first run measured −38.13 dB at signed bin
+7 and −67.89 dB at bin −14. In the edited run the density at both bins
fell by 3.01 dB. The rendered heat-map colours at both bin centres agreed
with the independent prediction in both runs. At full simulation speed
the viewer displayed the latest row, step 128, and reported 127 replaced
rows and zero admission skips. The headless check inspected every row.

Run `ctest --test-dir build-release -R 's7tests_education_sdr_psd|s7studio_gui_sdr_psd' --output-on-failure`
after building the two test binaries and the SDK smoke-test loader. The
[lab guide](SDR03/README.md) records the fixture hash, bin width, equivalent
noise bandwidth and rate-miscalibration experiment. Physical RX and
relocated release-artifact qualification remain open.

## SDR04 · Receiver imbalance and clipping

The [receiver diagram and guide](SDR04/README.md) replay 1,024 indexed stereo PCM16 samples through the production runtime. The independent integer reference checks every resulting I/Q pair, then fits DC and the two signed tone coefficients. On Fedora 45, gain 2 gave 9.54 dB image rejection, −63.80 dBFS integrated residual and zero rail hits. Gain 8 gave 3.65 dB image rejection and 768 I samples at the rails. The same two cases passed from an isolated install prefix containing the runtime and SDK components, with the installed lib64 on the library path.

```sh
ctest --test-dir build-release -R '^s7io_sdr_receiver$' -V
```

The Studio workflow `educationSdrReceiver` ran the saved diagram, changed I gain to 8, saved and reopened the edited diagram, and checked both spectra and all exported codes. The 512-bin display measured the ±6 kHz lines within 0.03 dB of the expected separation. The gain-8 capture also shows distortion at ±18 kHz. The initial run exposed a duration precision mismatch. The saved profile now uses 0.021333334 seconds so the nine-decimal run dialog includes all 1,024 steps. Repeat with `ctest --test-dir build-release -R s7studio_gui_education_media --output-on-failure`.

Live RX still needs a named radio, a known input, gain and rate readback, and a continuity record. Release-candidate qualification remains open.

## SDR05 · Heterodyne frequency translation

The [saved mixer and two-tone recording](SDR05/README.md) run for 768 steps at 48 kHz. On Fedora 45 the headless test reconstructed each output from two analytic tones at their translated frequencies. Every complex sample stayed within the two-quantizer bound of √2 PCM codes. At −9 kHz oscillator frequency, the measured DC carrier was 6143.938 + j4096.125 codes and the +1.5 kHz sideband was 0.089 + j2047.935 codes. Reversing the oscillator moved the lines to +18 and +19.5 kHz with less than half a code of residual DC. The installed runtime and lab reproduced both profiles from a temporary Linux prefix with the SDK libraries on the loader path.

```sh
ctest --test-dir build-release -R '^s7io_sdr_heterodyne$' --output-on-failure
```

The Studio case `educationSdrReceiver:SDR05` ran the saved diagram, edited the oscillator sign, saved and reopened it, then verified both output WAVs. Its signed 512-bin spectrum measured both tone levels within 0.015 dB of −12.94 and −24.08 dBFS at the four predicted frequencies. Repeat with `ctest --test-dir build-release -R s7studio_gui_education_media --output-on-failure`.

Live receiver gain, tuning and sample-rate readback, capture continuity, and pinned release-candidate evidence remain open.

## SDR06 · FIR channel selection and decimation

The [saved diagram, fixture and verifier](SDR06/README.md) exercise a production C64 frequency shifter and 4:1 resampler. Direct convolution matched both PCM components at all 768 output positions, including the startup transient. Independent four-branch evaluation matched the direct sum within 1e-8 PCM codes. The 12 and 48 kHz model-step profiles exported byte-identical recordings for each tuning. These checks also passed from a relocated Linux install with the runtime and SDK components.

| Tuning | Wanted at +1.5 kHz (PCM codes) | Alias frequency | Unfiltered alias (codes) | Exported alias (codes) |
| ---: | ---: | ---: | ---: | ---: |
| −6 kHz | 4095.939 | DC | 8192.000 | 0.884 |
| −16.5 kHz | 8192.102 | +3 kHz | 4095.781 | 0.707 |

The first Studio run sampled the held output at the 48 kHz model step. The saved profile uses the 12 kHz output cadence so each spectrum sample corresponds to one new output. The Studio case `educationSdrReceiver:SDR06` verified the two-sided 512-bin display (23.4375 Hz per bin), edited the tuning, saved and reopened the diagram, and verified both exported files. The +1.5 kHz bin agreed with each predicted amplitude within 0.05 dB.

The unfiltered column measures the mixed input sampled at every fourth index. All line amplitudes use the last 512 output positions. Live RX and pinned release-candidate qualification remain open.

```sh
ctest --test-dir build-release -R '^(s7io_sdr_decimation|s7studio_gui_education_media)$' --output-on-failure
```

## SDR07 · Feedback gain control and four-bit ADC

The [saved graph, stepped I/Q fixture and verifier](SDR07/README.md) compare each of 1,440 observed gain values to the closed-form response on four constant-amplitude intervals. Both ADC outputs matched exactly at every sample for each target. Gain reached its ceiling of 8 during silence, then recovered on the quiet tone. A separate unity-gain run checked −1, 0 and +1 PCM count around each of the 15 ADC transition thresholds on both channels and included both PCM rails.

| Target (FS) | Overloaded sample indices | Settled SQNR on indices 800–959 |
| ---: | --- | ---: |
| 0.46 | 480–490 | 21.214 dB |
| 0.32 | 480–488 | 15.296 dB |

On Fedora 45, the same checks passed in the build tree and from a relocated Linux install of the runtime and SDK components. The Studio case `educationSdrGainControl` verified the gain and detected level at the amplitude jump and at recovery from silence, together with their units and trace lengths. It reran the exported-sample oracle after editing, saving and reopening the graph. The reported gain is a linear amplitude ratio. Device gain readback, calibrated physical levels and release-candidate evidence remain open.

```sh
ctest --test-dir build-release -R '^(s7io_sdr_gain_control|s7studio_gui_education_media)$' --output-on-failure
```

## SDR08 · AM envelope and coherent detection

The [finite modulator and two-branch receiver](SDR08/README.md) run at 48 kHz. The independent oracle checks the generated and supplied I/Q against the analytic three-line signal at every index and measures the complex coefficients at 5.25, 6 and 6.75 kHz. Each recording drives the same receiver at three local oscillator phases. Both detector outputs matched the eight-sample moving-average reference within half a PCM code, including startup. The table gives the settled amplitude at 750 Hz.

| Phase error | Envelope detector (FS) | Coherent detector (FS) |
| ---: | ---: | ---: |
| 0° | 0.243726 | 0.243726 |
| 60° | 0.243726 | 0.121864 |
| 90° | 0.243726 | 0.000000 |

Studio ran the saved modulator and replayed its WAV in the receiver. The 0° and 60° scope traces matched the independent finite-window response at all 768 sample indices within 0.000025 FS. The 60° run used a saved and reopened phase edit.

Both recordings and all six receiver profiles passed on Fedora 45 from the build tree and a relocated install containing the runtime, SDK and hardware plugin components. The modulator wrote a finite WAV. Coax qualification requires an operator-controlled physical run and remains open, as does release-candidate verification.

```sh
ctest --test-dir build-release -R '^(s7radio_sdr_am_detectors|s7studio_gui_education_media)$' --output-on-failure
```

## SDR09 · FM discrimination and deviation

The [modulator, receiver, fixture and verifier](SDR09/README.md) exercise the production FM elements at 48 kHz. The analytic fixture and the independently generated modulator output each crossed the phase wrap 96 times in 768 I/Q samples. Unwrapping recovered −7499.79 to +10499.87 Hz. The verifier compared both quantized receiver outputs against the measured increments and causal FIR at every sample, including the first zero and the filter startup.

| Receiver deviation | Settled 750 Hz message amplitude |
| ---: | ---: |
| 12 kHz | 0.748197 |
| 18 kHz | 0.498793 |

Studio generated and replayed the finite FM recording, edited the receiver deviation, saved and reopened the diagram, and verified both scope traces and their units at all 768 positions. The raw phase channel in the exported WAV was byte-identical at the two calibrations. A modulator run with an ambiguous phase advance failed before publishing a recording. The same checks passed on Fedora 45 in the build tree and a relocated install with the runtime, SDK and hardware plugin components. Coax measurements and pinned release-candidate verification remain open.

```sh
ctest --test-dir build-release -R '^(s7radio_sdr_fm_deviation|s7studio_gui_education_media)$' --output-on-failure
```

## SDR10 · OOK/ASK symbol decisions and preamble detection

The [saved OOK/ASK graphs and verifier](SDR10/README.md) generated all 768 complex samples of the reference recording exactly. At the saved threshold the receiver decoded all 192 bits and reported four preamble ends at input indices 83, 275, 467 and 659. A drift of 8 FS/s produced 48 wrong bits and removed the final two markers. Raising the off level to 0.09375 FS for two-level ASK produced 100 errors with the OOK threshold. Moving the threshold to the new midpoint (plus 0.000002 FS) restored all bits and markers.

Each SNR profile exercised 16,384 equiprobable bits across eight seeded trials with independent I/Q noise. The independent verifier checked each sample decision and symbol-end marker, including accidental preambles in the random payload.

| Eb/N0 | Errors | Measured BER | 99.9% Wilson interval | Ideal midpoint BER |
| ---: | ---: | ---: | ---: | ---: |
| 0 dB | 2,572 | 0.15698 | 0.14786–0.16656 | 0.15866 |
| 4 dB | 916 | 0.05591 | 0.05029–0.06211 | 0.05650 |
| 8 dB | 107 | 0.00653 | 0.00476–0.00895 | 0.00600 |

Studio ran the saved modulator, replayed its output and compared all 768 displayed sample, threshold and marker values with the reference. The drift run used a saved and reopened edit. All headless profiles passed on Fedora 45 in the build tree and from a relocated runtime/SDK install. The model assumes known carrier phase and symbol cadence. The physical coax run and pinned release-candidate checks remain open.

```sh
ctest --test-dir build-release -R '^(s7io_sdr_ook|s7studio_gui_education_media)$' --output-on-failure
```

## SDR11 · Continuous-phase binary FSK

The [saved modulator, correlator receiver and verifier](SDR11/README.md) ran at eight I/Q samples per symbol. Both the 6 kHz and 3 kHz tone spacings matched every predicted complex PCM pair across symbol boundaries. The orthogonal recording matched the distributed fixture exactly. The two correlators and bit decision matched direct, symbol-local projections. Narrowing the spacing produced a mean non-selected amplitude of 0.640705 times the input, against a prediction of 0.640729. Both spacings decoded all 96 clean symbols correctly.

| Eb/N0 | Errors / bits | Measured BER | 99.9% Wilson interval | Noncoherent orthogonal theory |
| ---: | ---: | ---: | ---: | ---: |
| 4 dB | 2368 / 16384 | 0.144531 | 0.135727–0.153805 | 0.142404 |
| 7 dB | 710 / 16384 | 0.043335 | 0.038395–0.048878 | 0.040800 |
| 10 dB | 47 / 16384 | 0.002869 | 0.001784–0.004610 | 0.003369 |

On Fedora 45 the same cases passed from the build tree and a relocated runtime/SDK install. Studio generated and replayed the finite recording, changed the mark mixer tuning, saved and reopened it, and verified both displayed symbol-end correlations within 0.000025 FS. Coax and release-candidate qualification remain open.

```sh
ctest --test-dir build-release -R '^(s7io_sdr_fsk|s7studio_gui_education_media)$' --output-on-failure
```


## SDR12 · Coherent BPSK and four-level PAM

The [lab and verifier](SDR12/README.md) reproduced all 768 complex PCM samples from the signed symbols and quarter-rate carrier. The saved receiver matched the independent Euclidean decision for every clean symbol. A π receiver phase error reversed all 96 signed symbols. Studio ran the transmitter and receiver, then saved, reopened and reran the phase edit. The constellation showed four points on the I axis in FS. The final symbol moved from +3/16 to −3/16 FS.

Each SNR used eight seeded trials of 2,048 symbols per alphabet. Measured bit-error rates at 2, 4 and 6 dB were 0.038879, 0.012207 and 0.002441 for BPSK and 0.101593, 0.058777 and 0.028168 for Gray four-level PAM. All six independent Gaussian-region predictions fell within the estimated 99.9% normal intervals computed from per-symbol bit-error fractions. A relocated native runtime/SDK install reproduced the results. Evidence covers simulation, finite I/Q playback and native Studio. Physical CABLE and release-candidate qualification remain open.


## SDR13 · Gray QPSK and 16-QAM

The [mapper, receiver and numeric checks](SDR13/README.md) reproduced all 768 complex PCM pairs for each alphabet. The test compares every axis decision with Euclidean distances and every 16-symbol RMS EVM output with a direct complex difference. A quarter turn changed every clean label and gave approximately 141.4% aggregate EVM. A half-gain error yielded approximately 50% EVM in both modes, preserving all QPSK signs and corrupting 75% of 16-QAM words. Native Studio ran the 16-QAM mapper, saved and reopened the phase edit, and verified ordered I/Q pairs and rolling EVM against the known symbols.

At each operating point the headless receiver processed eight independent 2,048-symbol trials. All twelve Gaussian-region predictions fell inside approximate 99.9% intervals based on the sample variance of per-symbol loss. At 6 dB QPSK measured SER 0.004700 and BER 0.002350 (predicted 0.004771 and 0.002388). For 16-QAM the corresponding measurements were 0.108826 and 0.028015 (predicted 0.108378 and 0.027871). The relocated native runtime and SDK reproduced the results. Physical CABLE and release-candidate qualification remain open.


## SDR14 · Root-raised-cosine pulse shaping

The [graphs and verifier](SDR14/README.md) reproduced the original stereo recording and matched direct convolution on both PCM axes for every sample. Two unit-energy 65-tap filters centered the isolated impulse at sample 64. For rolloffs 0.25 and 0.5 the finite symbol-spaced interference bounds were 0.017169 and 0.004031 per unit symbol amplitude. With the saved rolloff, sampling on time gave normalized RMS error 0.007073. Sampling four ticks late raised it to 0.886582. Native Studio saved and reopened the half-symbol clock edit and verified both held traces.

Matched-filter BER at 2, 4 and 6 dB measured 0.037354, 0.013062 and 0.002075 over eight independent trials of 4,096 bits per setting. Each 99% interval for measured minus predicted BER included zero. The local verifier and relocated runtime/SDK exercised simulated symbols and finite I/Q replay. Physical CABLE and release-candidate qualification remain open.


## SDR15 · Aligned bit and symbol error rates

The [counter graph and independent verifier](SDR15/README.md) checked every running count and rate for BPSK and QPSK. The 768-symbol 2 dB QPSK recording produced 56 wrong bits and 54 wrong symbols. Delaying the reference by one symbol gave 788 wrong bits and 591 wrong symbols. A four-symbol fixture verified the two-bit error, single-bit error and decision tie. Studio ran both alignments, saved and reopened the edit, and checked the BER and SER traces at 256, 512 and 768 symbols.

At each of 2, 4 and 6 dB, eight trials of 2,048 symbols per alphabet placed both theoretical rates inside their 99.9% Wilson intervals. At 4 dB QPSK measured BER 0.012848 and SER 0.025452 against predictions 0.012501 and 0.024845. BPSK measured 0.013367 for both rates. The relocated native install reproduced all cases. Evidence covers simulation and finite I/Q playback. Physical CABLE and release-candidate qualification remain open.


## SDR16 · BPSK carrier recovery

The [feedback graph and verifier](SDR16/README.md) exercised a phase-wrapped detector, frequency accumulator and numerically controlled oscillator on signed PCM I/Q. An independent complex recurrence matched every corrected sample, frequency estimate and phase-error output. Runs acquired −180, +180 and +900 Hz with less than 0.02 Hz absolute residual over the final 64 samples. A mid-record change from +180 to −180 Hz tracked both plateaus. A π input rotation left the final frequency estimate correct and inverted all 64 final sample signs. A known pilot resolved the ambiguity.

At +2500 Hz the 16 ms run ended with an estimate of +83 Hz, a measured residual of +2412.987 Hz and 77 half-cycle slips. Native Studio saved and reopened the additional-offset edit and checked the frequency and phase traces for acquisition and failure. The relocated native installation reproduced all six cases. This evidence covers simulation and finite I/Q replay. Physical CABLE and release-candidate qualification remain open.


## SDR17 · Fractional symbol timing recovery

The [receiver and verifier](SDR17/README.md) compared every symbol strobe with the causal input tick and fractional time from an independent interpolating receiver. Both held I/Q values matched linear interpolation at every decision. For a source period of 8.04 samples and initial center 1.8, the graph emitted 191 decisions, with 0.1087 sample RMS timing error and zero symbol errors over the final 48. Disabling feedback on the identical recording produced one slip, 3.4458 samples RMS error and eight wrong tail symbols. Separate source periods of 7.96 and 8.00 acquired with zero slips. At 8.50 the loop slipped eleven times in the finite run.

Native Studio ran the graph, saved and reopened the feedback edit, and verified the period trace and symbol strobes in both modes. A relocated native runtime/SDK reproduced all five numeric cases. Evidence covers simulation and finite I/Q playback. Physical CABLE and release-candidate qualification remain open.


## SDR18 · Preamble correlation and frame acquisition

The [acquisition graph and verifier](SDR18/README.md) checked every correlation score, preamble end, payload count, completion, abort, origin and decoded byte. The exact threshold decoded three complete packets. A payload gap at index 203 aborted the packet starting at 188, a preamble gap suppressed the candidate at 279 and EOF left four missing payload symbols for origin 751. Moving a gap through each of the 21 positions of a frame preserved acquisition of the immediately following intact packet.

Lowering the threshold from 13 to 11 recovered the damaged packet at 103, accepted the decoy at 475 and admitted four background windows. Exhaustive isolated-word replay accepted exactly 1 and 14 of the 8,192 possible words respectively. Native Studio verified the score and event traces after saving and reopening the threshold edit. A relocated native runtime/SDK reproduced the numeric cases. Physical CABLE and release-candidate qualification remain open.


## SDR19 · Two-path estimation and equalization

The [training graph and verifier](SDR19/README.md) recovered both clean real two-tap channels from 64 observations. An independent orthogonalized fit checked both normal equations. An explicit convolution with the geometric inverse impulse response matched every exported I/Q sample, including training handoff. For the saved channel (1, 0.625), the RMS axis error on the final 512 samples was zero at PCM resolution and 0.625 of the symbol amplitude in bypass.

With the same seeded noise, the saved channel produced normalized RMS error 0.010006. A deep-notch channel (1, −127/128) produced 0.117026. Rank-deficient training and a stronger delayed path both produced an invalid status and raw passthrough. Native Studio saved and reopened the bypass edit and verified both amplitude traces. A relocated native runtime/SDK reproduced all seven cases. Evidence covers simulation and finite I/Q playback. Physical CABLE and release-candidate qualification remain open.


## SDR20 · OFDM orthogonality and cyclic prefix

The [saved transmitter, receiver and verifier](SDR20/README.md) exercised the installed SDK plugin's C32[4] inverse and forward FFTs, explicit prefix serialization and a continuous two-path channel. Every transmitted PCM pair matched direct inverse DFT synthesis. Every received bin matched a direct forward DFT of its linear-convolution window. The frame strobe qualified 191 complete symbols at the predicted sample indices. A separate single-tone sweep exercised all four basis vectors.

With a one-sample echo the one-sample prefix preserved the circular-convolution response and zero leakage into all empty bins. A two-sample echo produced peak null leakage of 1448.2 PCM codes in the QPSK fixture and 512 codes in the basis sweep. Native Studio ran both diagrams, saved and reopened the excess-delay edit and verified the held null and occupied-bin traces. The relocated runtime, SDK and separately installed s7spectral plugin reproduced both profiles. Physical CABLE and release-candidate qualification remain open.

## SDR21 · OFDM pilot tracking

The [receiver and verifier](SDR21/README.md) recovered 158 complete frames at each of three imposed carrier offsets. Estimates for +725, −1150 and 0 Hz were +724.8855, −1150.3070 and 0 Hz. Both equalized data bins together had RMS EVM below 0.046% in each case.

Swapping the pilot references raised EVM to 199.998%. A one-sample timing error raised it to 200.517%. Absent training suppressed every frame. A single-frame channel null suppressed only that frame, leaving 157 valid frames. A relocated native runtime, SDK and spectral plugin reproduced all seven cases. Native Studio exercised the saved receiver, swapped the references and reopened the edited diagram. Physical CABLE and release-candidate qualification remain open.

## SDR22 · Finite link and cable comparison

The [bench, TX fixture and comparison procedure](SDR22/README.md) exercised 1,536 I/Q pairs per run. For imposed offsets of +750 and −1,500 Hz the receiver estimated +750.0012 and −1,500.0011 Hz. Pilot gain was −12.0412 and −12.0406 dB. Held-out QPSK RMS EVM was 0.0180% and 0.0175%. Every received pair matched the complex rotation within final PCM rounding.

The comparator read the same bursts from prefixed capture files using an independent sample index. It rejected an incomplete burst, a clipped capture, a missing pilot, insufficient path attenuation, a nonfinite calibration field and a pilot power discrepancy outside the stated uncertainty. Studio measured the two spectral peaks and reopened the edited diagram. A relocated native runtime/SDK reproduced the results. Physical power, waveform, normal shutdown and cancellation evidence remain pending, as does release-candidate qualification.

## SDR23 · Mode S frame timing and DF17 parity

The [receiver and oracle](SDR23/README.md) checked all 2,000 event and octet pairs of an original synthetic I/Q recording. The published DF17 example and an independently generated test frame passed at samples 247 and 487, with a third acceptance at 1719. A bit flip failed parity at 739. A 56-bit DF11 frame completed at 877 as unsupported. A malformed pulse pair and a discontinuity aborted their respective frames. A malformed preamble produced no start and a truncated tail produced no acceptance.

A second record with a correctly checksummed 112-bit DF18 frame confirmed that long format and zero remainder alone do not qualify a frame as DF17. Noise-only input produced no events. The compiler rejected a 1 MHz graph against the decoder's 2 MHz requirement. A relocated runtime and radio plugin reproduced the offline results. Native Studio ran the saved receiver, reopened the edited threshold and verified the accepted and suppressed event traces. Independently recorded RF I/Q, live antenna RX and release-candidate qualification remain pending.

## SDR24 · Independent receiver clocks

The [clock comparison](SDR24/README.md) exercised five pairs of independently sampled synthetic records. All 9,600 pairs of power and complex cross-product values per run matched direct I/Q arithmetic within one final PCM rounding. For injected rates of +400 and −650 ppm, the estimates were +397.7 ± 15.4 and −648.3 ± 11.0 ppm (one fit standard error). Carrier offsets were +24.992 and −47.995 Hz. The zero-offset control produced +0.025 ppm. The saved run had 0.1905 samples of residual timing jitter.

Independent pilot envelopes failed the correlation gate. Independent per-block phase resets retained the envelope-based rate estimate while reducing corrected phase consistency from 0.99999 to 0.39707. With only frame indices, arrival-time difference remained unknown. Synthetic frame-zero epochs with a shared reference yielded 2,209.44 µs, with 1.78 µs fit standard error and a separate 0.50 µs epoch error bound. The comparator rejected unshared clock domains, host arrival provenance and incomplete continuity. Native Studio verified increased power error after editing and reopening the delay. The relocated runtime/SDK reproduced the estimates. Physical two-radio drift, RF phase, latency and release-candidate qualification remain open.
