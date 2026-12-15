# Hardware I/O live tests — 2026-11-16

These opt-in experiments exercised the production providers after the initial
mock-backed implementation. Both lab hosts ran Fedora 45 Linux with PipeWire
1.6.11 and PortAudio 19.7; the public build used GCC 16.2.1 and SoapySDR 0.8.1.
The second host's name does not imply Windows qualification. Device addresses,
radio-specific fixtures and private adapter details are retained outside this
public repository.

## Audio results

All digital loops used 48 kHz interleaved F32 stereo with explicit named virtual
endpoints. Marker length was 96,000 simultaneous frames. Test routes were created
temporarily, without changing system default endpoints, and removed afterward.

| Experiment | Observed result |
| --- | --- |
| Local native PipeWire playback → sink monitor capture | Stereo marker bit exact; maximum absolute error 0 |
| Local PortAudio playback/capture through ALSA's PipeWire device | Stereo marker bit exact; maximum absolute error 0 |
| Remote PortAudio playback/capture through ALSA's PipeWire device | Stereo marker bit exact; maximum absolute error 0 |
| Native PipeWire two-host return loop | Both stereo markers, 23 seconds apart, bit exact; all seven processes exited successfully |
| Local USB audio input, native PipeWire and PortAudio separately | 96,000 stereo frames per backend, finite samples, no reported fault; only statistics retained |

The two-host harness ran its source for 28 seconds and return capture for
38 seconds. The reference contained 1,728,000 frames and the return 1,824,000.
Both markers gave a **394.29 ms software round-trip estimate**, using local
host read-completion anchors and nominal sample rate. This includes application
queues and scheduling uncertainty; it is not an acquisition/presentation
timestamp or calibrated physical latency.

The network leg was **SSH raw PCM**, not the S7 wire protocol or a production
multi-boundary graph. Virtual endpoints do not qualify independent physical
clocks, long-term drift, a physical DAC/cable loopback, or remote physical audio
hardware. The remote host exposed virtual audio endpoints only.

Failure injection also exercised real callbacks and routing:

| Injection | Observed result |
| --- | --- |
| Capture owner stalls 100 ms, 1,024-frame application queue | Overflow after a valid prefix of 5,120 frames |
| Playback owner stalls 500 ms, 8,192-frame queue | Underflow; 8,192 accepted frames and 15,360 separately counted emergency output frames |
| Remove the explicitly selected virtual endpoint | Disconnected after 4,608 valid frames; process returned in about 24 ms without falling back to another source |

## Findings fixed

1. Native PipeWire sink-monitor capture needed explicit `capture_sink=true`.
   Explicit targets now disable policy fallback, movement and reconnection.
   Regression tests check the properties sent to the real adapter's fake C API.
2. PipeWire `GAP`/`EMPTY` buffers denote neutral media. Capture now produces
   zero-filled frames without reading absent backing storage; corrupted data and
   later discontinuities still fault. A fake-buffer regression covers silence.
3. An IIO TCP disconnect initially terminated the process with SIGPIPE. Linux
   backend calls now block it on the calling thread, consume only a newly pending
   signal when appropriate, and restore the caller's mask and errno. Process-wide
   disposition and caller-blocked/pending signals are preserved. A socketpair/fork
   regression includes an unprotected negative control. Providers must guard
   backend operations outside the base stream hooks as documented in the SDK guide.
4. The separately maintained radio adapter shortened every transfer deadline to
   100 ms. It now respects the caller's remaining deadline and registers token
   cancellation to interrupt the native transfer. Its own contract regression
   covers deadline conversion.

## Radio evidence and limits

The separate private provider completed RX graph runs on two AD936x-family
radios, exercised native and converted types, reversed a two-channel request,
and tested cancellation. The public Soapy provider separately completed C32 and
CI12 capture on one radio; a CI16 request correctly failed because its reported
native full scale was 2,048 rather than 32,768.

With explicitly authorized 2.4 GHz transmission, changing a generated tone's
offset moved the detected peak by the corresponding amount. On/off comparisons
separated that response from a stationary unrelated spur. This is RF signal
evidence, not a measurement of radiated power, channel phase coherence or gain
calibration. Detailed settings and spectra remain with the private provider.

A scoped TCP proxy injected a 200 ms backend delay, then disconnected only its
own IIO session. After the fixes the process survived the delay, preserved a
98,304-frame prefix, reported continuity loss with native EPIPE, and exited
about 2.6 ms after disconnect. A fresh direct RX session then passed. Token-only
native cancellation returned in about 0.1 ms. No physical unplug was tested.

Observed host delivery in the nominal 2.5/4 MSPS experiments was roughly
1.2–2.2 million frames/s. The bottleneck was not isolated, and hardware loss
counters were unavailable. Successful API calls therefore **do not certify
lossless full nominal-rate capture**. Exact sample-rate readback remains required;
a requested 2,400,000 Hz that read back as 2,399,999 Hz was rejected.

Both radios' original controls were saved before testing. Driver PHY
reinitialization was needed to remove loaded FIR state and restore the original
internal DAC clock chain. After reapplying saved settings, 95 selected checks
matched on each radio, including FIR state and RX/TX path rates. AGC-controlled
gain may naturally change after AGC is reenabled.

### Public SDR provider and BR-S bench (2026-12-15)

On `36fdb9a`, 38 SDR checks passed, including the saved lab verifiers,
Studio and the spectral SDK checks. The public Soapy provider delivered
72 million C32 frames on each of the two network radios in 30.04 s and
30.33 s. Both cancelled, recovered after a scoped TCP disconnect, and
passed fresh bounded reads. Each delivered 262,144 native CI12 frames
in range and rejected the incompatible CI16 request. Hardware timestamps
and hardware loss counters were unavailable.

Both radios also supplied 4,096 C32 frames to the same saved BR-S graph.
Live output and file replay matched byte for byte and agreed with the
independent FIR oracle. The USB path to `analog.local` passed the same
check during the initial LibreSDR run.

The maintainer then swapped `analog.local` for the USB ADALM-PLUTO. The
Pluto reported Rev. C and delivered 72 million C32 frames in 30.07 s at a
2,399,999 Hz device readback. It passed cancellation, restart, native CI12
capture, CI16 mismatch rejection and the 4,096-frame BR-S check. Its
BR-S live output and replay matched byte for byte and agreed with the
independent FIR oracle. A scoped disconnect on the Ethernet-over-USB
interface returned a receive timeout, and a fresh direct USB capture
passed. The Pluto TX oscillator and DDS were disabled before capture
and left off afterward.

Inside the shielded room, known pilots and the QPSK payload were received
in both directions. At 2.440 GHz a 12 dB manual RX gain step changed the
received pilot by 11.28 dB and 11.23 dB on the two paths. The pilot dropped
28.5–40.2 dB after finite output or cancellation in the 2.431 GHz runs.
Both LibreSDR TX oscillators were powered down at the end. These results
cover the available antenna path. The SDR08–SDR21 coax exercises are
optional for 0.3.0. [Run evidence](performance/sdr_h4_br_s_2026-12-15.json)

### Pluto and LibreSDR shielded link (2026-12-15)

At 2.440 GHz, the Pluto received both S7-streamed LibreSDR pilots.
Combining 21 received QPSK repetitions recovered the exact payload
with 14.59% RMS EVM on the combined symbols. In the reverse direction,
the LibreSDR detected the Pluto's built-in DDS pilots at 18.1 dB and
16.8 dB above the off-window levels. Their spacing was 210.06 kHz
for a requested 210 kHz.

The LibreSDR detected no qualifying pilots in the reverse S7-streamed
trials with C32 or native CI16 input, even though S7 accepted the TX
frames. The DDS run verifies the reverse antenna path. The Pluto's
streamed TX remains unverified. Both transmitters and DDS outputs
were off after the run. [Run evidence](performance/sdr_h4_br_s_2026-12-15.json)

## Reproduction and automated checks

Build the opt-in `s7hardware_probe` and follow
[tools/hardware/README.md](../tools/hardware/README.md). It exercises direct
provider calls; scalar graph invariants remain covered separately. The public
two-host harness is `tools/hardware/audio_loopback.py`. Normal CTest never
discovers devices or transmits RF.

Final regression commands:

```sh
cmake --build /tmp/s7-hardware-build --parallel 3
cmake --build /tmp/s7-hardware-build --target \
  s7hardware_smoke s7hardware_backend_signal_smoke s7hardware_plugin_smoke \
  s7audio_smoke s7audio_portaudio_smoke s7audio_pipewire_smoke \
  s7sdr_smoke s7sdr_soapy_smoke s7core_step_rollback_smoke \
  s7core_rate_inference_smoke --parallel 3
ctest --test-dir /tmp/s7-hardware-build \
  -R 's7(hardware|audio|sdr)|s7core_(step_rollback|rate_inference)_smoke' \
  --output-on-failure
ctest --test-dir /tmp/s7-hardware-sanitizer --output-on-failure
ctest --test-dir /tmp/s7-hardware-nodeps -R s7hardware --output-on-failure
```

Final results: 14/14 focused Debug checks, 7/7 public module sanitizer checks,
7/7 backend-disabled profile/SDK checks, and 1/1 private adapter check in each
optimized and sanitizer build passed. The sanitizer harness instruments the new hardware/audio/SDR modules and tests;
it links an installed, uninstrumented `s7core`. Separate private adapter checks
do not depend on publishing its source. See the
[implementation guide](HARDWARE_IO.md) for the initial execution profile and
remaining features. Results are observations of this bench, not universal
backend/device qualification.

## AU02 PortAudio duplex device checks

On 2026-12-03 the production runner opened a single ALSA PortAudio
stream on the Realtek ALC256 analog device (`hw:1,0`). Each run
captured 48,017 stereo I16 frames at a negotiated 48 kHz. An I16 zero
constant fed both playback channels, allowing the device lifecycle and
finite tail to be exercised with silent output.

| Callback frames | Queue and startup silence (frames) | Graph / capture / playback frames | Emergency frames | Driver-reported input / output latency |
| --- | --- | --- | --- | --- |
| 128 | 1024 | 48,017 / 48,017 / 48,017 | 0 | 10.67 / 10.67 ms |
| 64 | 192 | 48,017 / 48,017 / 48,017 | 0 | 8.00 / 8.00 ms |

Both runs returned OK after the stream became inactive following the final
callback. At 48 kHz, the 192-frame startup delay places the first graph
output 4 ms into the application output stream. The driver values describe
its own buffering. Analog input-to-output latency requires a wired
identity run and an independent measurement reference.

## AU02 analog loopback on the BOMGE interface

On 2026-12-12 the saved AU02 identity diagram ran through `s7hw --run` with
the BOMGE USB interface (C-Media 0d8c:0247) wired output 0 → input 0 and
output 1 → input 1. Output 0 carried a −32 dBFS reference chirp every second
and output 1 carried the graph output, so the marker offset between the two
capture channels is the analog in → S7 → analog out latency. Every run also
compared each graph output sample with its captured input and required one
constant delay. [Method and tool](../../tools/hardware/README.md#analog-loopback-latency-of-the-au02-identity-diagram),
[per-run results](performance/au02_analog_loopback_bomge_2026-12-12.json).

| Route (48 kHz, 30 s runs unless noted) | Profile block:queue | Passed | In → out latency |
| --- | --- | --- | --- |
| PortAudio duplex, ALSA `hw:2,0`, latency 128 | 64:128 | 4/5 | 477–478 frames (9.94–9.96 ms) |
| same | 64:192 | 5/5 | 541–542 frames (11.27–11.29 ms) |
| same | 64:256 | 4/5 | 604–605 frames (12.58–12.60 ms) |
| Native PipeWire duplex, Pro Audio profile, 20 s | 256:1024 | 3/3 | 1821 frames (37.94 ms) |
| same | 64:256 | 3/3 | 1053 frames (21.94 ms) |

S7 adds exactly `queue_frames`; the rest is the device path: 348–350 frames
(7.27 ms) through `hw:2,0` and 797 frames (16.6 ms) through the PipeWire
graph. Service time from a capture read to its playback write had a p99.9 of
0.1–0.2 ms and a maximum of 0.76 ms, against a 1.33 ms period. Every failed PortAudio run under normal load was
an **unreported** step of +132 to +141 frames: S7 saw no fault, flag or
emergency frame. A PortAudio-only passthrough without S7 showed the same
steps (2 of 7 runs on `hw:2,0`; 3 of 5 through ALSA's PipeWire plugin), so
they arise below S7. PortAudio 19.7's ALSA full-duplex path drops an input
period without a flag when playback is not ready, which matches these steps.
Smaller PortAudio settings failed explicitly with an underflow.

Load: with 4 busy workers 3/3 runs passed; with 16 workers 0/15 passed at
normal priority and 0/6 at nice 19, each with an explicit overflow or
underflow fault. The 16-worker results come from an unprivileged desktop
session, where the PortAudio callback thread has no real-time priority.

Native PipeWire duplex requires both directions on one clock. In the card's
default analog-stereo profile PipeWire names the clocks `api.alsa.c-2` and
`api.alsa.p-2` and adaptively resamples one side; the in → out delay then
wandered by about ±200 frames within 10 s, so S7 refuses that
configuration. In the Pro Audio profile (clock `api.alsa.2`) the delay was
constant whenever the PipeWire server ran without errors. In earlier
diagnostic runs at 64–256-frame quanta, `pw-top` reported errors on the
BOMGE server nodes and S7 stopped each such run with ContinuityLost
(code 1, a skipped graph cycle) instead of passing a gap through.

A later check on 2026-12-12 added server xrun detection through the
PipeWire profiler. In 11 runs of 20 s (64:256, 32:64 and 64:128) the profiler
bound every time. One run stopped with ContinuityLost code 11 in its first
cycle; the other 10 ended with `status=ok`. Seven of those held one constant
delay: 8.40 ms at 32:64, 9.02–10.67 ms at 64:128 (different between runs)
and 12.35–12.40 ms at 64:256. Three stepped by +57 to +70 frames with no
xrun counted anywhere. Later runs the same day narrowed this down without
finding the cause, and found undetected marker corruption at 32:64 and
64:256; see the [open problem](OPEN_PROBLEMS.md#audio-device-path-continuity).
The analysis tool now looks for each marker near the previous marker's
delay first: its loudest-segment search had reported weak returned markers
as missing when a louder click fell in the search window.

The 10 ms target is met only by PortAudio on `hw:2,0` at 64:128, and that
route can step silently. Neither route is qualified yet: the native route
needs repeated runs with server-side error monitoring, and lower PipeWire
device latency needs node period and headroom settings. See
[open problems](OPEN_PROBLEMS.md#audio-device-path-continuity).

On 2026-12-13 a qualification attempt ran native PipeWire `256:512` (stock
PipeWire settings) in 5-minute runs. Clean runs were exact: 299 markers at
one delay (25.85 ms identity, 25.79 ms with a one-sample `Delay` per
channel, 15.2 ms of it the device path), per-block service time 0.04 ms
median and 0.16 ms p99.9, about 4% of one core. But 3 of 5 normal-load runs
stepped silently by +68 frames in their first 13 s, and all 3 stressed runs
stopped with code 11 (server xrun). AU02 is not qualified on this interface
([evidence](performance/au02_native_qualification_bomge_2026-12-13.json)).

On 2026-12-14 a raw ALSA loop on `hw:2,0`
([`alsa_lowlatency_probe.c`](../tools/hardware/alsa_lowlatency_probe.c))
switched the kernel's USB low-latency playback mode per stream. With the
mode on, as PipeWire and PortAudio leave it, 3 of 3 5-minute runs stepped by
+143 frames 13-30 s in; with it off, 0 of 3
([evidence](performance/usb_lowlatency_ab_bomge_2026-12-14.json)). The
fourth pair was lost when the card was moved and briefly disconnected.

### BOMGE buffered PipeWire profile (2026-12-14)

Fedora 45, PipeWire 1.6.12, GStreamer 1.28.9 and kernel 7.3.8. The BOMGE
used Pro Audio, 48 kHz stereo and separate physical reference and return
cables. USB low-latency playback stayed enabled. Four unmodified PipeWire
trials stopped on server xruns. With 128 frames of playback headroom, two
20-second `64:128` trials held 8.31–8.33 ms. The longer normal and stress
trials at that setting stopped on server xruns.

With a 256-frame ALSA period, four periods at both endpoints, 256 frames
of ALSA playback headroom and S7 at `256:512`, AU02 delivered 14,400,000
graph and playback frames in each five-minute trial. All 299 markers per
trial held one sample offset. Normal load measured 30.4792 ms and 16
nice-19 stress workers measured 28.3125 ms. Those values are the median,
p95, p99 and worst within their respective trials. A sample is 20.83 µs at
48 kHz. The p99 service times were 0.094 ms and 0.056 ms. Both runs reported
zero emergency output and their analog traces stayed continuous. The
under-10-ms target remains open for sustained use on this card.

[Bench settings](../tools/hardware/README.md#bomge-buffered-pipewire-profile)
and [run evidence](performance/bomge_audio_2026-12-14.json).

### BOMGE live guitar acceptance (2026-12-15)

The maintainer plugged the guitar into BOMGE input 1 and confirmed audible
signal and overdrive in S7 Studio after correcting the interface's loopback
switch. The maintainer accepted the AU06 and AU12 guitar checks as complete
for 0.3.0. All four AU06 and AU12 offline and simulated-duplex regressions
also passed on `36fdb9a`. The listening check supplies qualitative evidence. The
[buffered BOMGE measurements](#bomge-buffered-pipewire-profile-2026-12-14)
supply the separate cable-loopback latency and load evidence.

## MP3-Audio guitar equalizer screening

On 2026-12-03 the five-band AudioEqualizer ran locally with the MP3-Audio
USB interface supplying both capture and playback. The Linux USB descriptor
and both open ALSA endpoints reported stereo I16 at 48 kHz. The PortAudio
JACK client used the PipeWire route named `MP3-Audio Pro`. Inspection of
active links confirmed both physical capture ports and both physical playback
ports. Channel 0 fed the equalizer. A zero gain after the equalizer muted
its contribution during testing.

The shared graph's observed period was 1024 frames (21.33 ms). With that
application block and a 3072-frame playback queue, the run processed and
drained all 96,017 frames with zero emergency output. Requests for 128,
96, 64 and 48 application frames with two-block playback queues all
underflowed at startup on this route. A client latency suggestion also
failed to produce a clean low-latency run. Smaller S7 I/O blocks alone
therefore did not establish a playable configuration. Test a shorter
negotiated device/graph period and confirm it during streaming before
measuring the processed analog path against the 4–5 ms guitar target.

With the shared PipeWire period set to 64 frames, the muted guitar diagram
underran with a 128-frame playback queue. Increasing the queue to 192
frames delayed the underrun until 261,248 graph frames. At a 128-frame
period and 256-frame playback queue, all 480,017 frames passed with zero
emergency output. The shared period override was restored to its previous
value. A second 480,017-frame run passed using the client-scoped launch
setting `PIPEWIRE_QUANTUM=128/48000`. The
[Studio guitar diagram](../examples/audio/mp3_audio_guitar_eq.s7diagram)
uses this second block and queue configuration, starts with flat EQ and
sets monitor gain to 0.25. The analog latency target is still unmeasured.

In the audible trial, the player reported good sound with MP3-Audio in
both directions. With Pocket Master capturing at 44.1 kHz and MP3-Audio
playing at 48 kHz, the player heard intermittent clicks while playing.
One run stopped on playback underrun. During a separate 11-second
observation, the aligned S7 output followed the PipeWire capture signal
at the configured gain of 0.25, with a peak residual of −92.6 dBFS.
The clicks' origin remains unresolved. Further analog latency measurements
are deferred until a single professional interface is available.
