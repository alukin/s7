# Sound and SDR I/O

The public implementation consists of `s7hardware` (contract, scalar boundary
and device-paced run owner), `s7audio` (independent PortAudio and native
PipeWire implementations), and `s7sdr` (common SDR elements and optional
SoapySDR provider). The private AD936x provider is maintained and built outside
this repository against the installed SDK. Public builds use system libiio 0.x
(0.24 or newer) when available for the Soapy PlutoSDR idle controls. No GNU
Radio or private audio implementation was copied into these modules.

The [hardware contract](../../doc/S7_Hardware_IO_Contract.md) and ADR-026 describe
the direction. This guide identifies the implemented first profile and its
qualification limits. The [live test report](HARDWARE_IO_LIVE_TESTS.md) records
the first opt-in audio and radio experiments and their measured limits.

## Build and installation

```sh
tools/install_deps_fedora.sh --no-studio
# Ubuntu: tools/install_deps_ubuntu.sh --no-studio
cmake -S . -B build-hardware -DS7_BUILD_STUDIO=OFF \
  -DS7_PORTAUDIO=ON -DS7_PIPEWIRE=ON -DS7_SOAPYSDR=ON
cmake --build build-hardware --parallel 2
cmake --build build-hardware --target build-tests --parallel 2
ctest --test-dir build-hardware -R 's7(hardware|audio|sdr)' --output-on-failure
cmake --install build-hardware --prefix /path/to/install
```

Each backend accepts `AUTO` (build when its development package is found),
`ON` (fail configuration if unavailable), or `OFF` (do not discover/link it).
PipeWire is Linux-only. A simulation-only build sets all three to `OFF`; its
SDK, elements and offline graph checks remain available. `build_for_linux`
requires all three unless `--no-hardware` is given. Linux dependency scripts
offer the same opt-out. These scripts install public dependencies only.

`S7_BUILD_SDR=OFF` excludes the complete SDR module and its element plugin while
keeping sound and the shared hardware contract. It defaults to OFF on Windows
and ON elsewhere. The Windows wrapper requires PortAudio and disables both
PipeWire and SDR; see [Windows builds](WINDOWS_BUILD.md). The examples
`portaudio_capture.json` and `portaudio_playback.json` use this portable backend.

The SDK component is `s7sdk`; CMake consumers use
`find_package(s7hardware 0.3 CONFIG REQUIRED)` and link `s7::s7hardware`,
`s7::s7audio` and/or `s7::s7sdr`. Headers live under `include/s7/`.
Element plugins `libs7audio-elements.so` and `libs7sdr-elements.so` install under
`${libdir}/s7/plugins`. Their metadata/factories perform no hardware I/O.
Load them through the usual runtime/Studio plugin discovery for editing and
validation. Their `step()` refuses execution without an explicit hardware owner.

Studio discovers these plugins at startup in a development build or an
installation. The Element Library places audio boundaries under **Sound and
Video** and SDR boundaries under **Radio**. The Radio library also provides
complex baseband AM and FM modulators and demodulators. Match the AM depth
(greater than zero) or the FM sample rate and deviation between the modulator
and demodulator to recover the normalized message. The FM discriminator
reports the raw phase change in radians per sample. Filters and resamplers
are under **Signal Processing**.

The [stereo FM receiver diagram](../examples/sdr/fm_receiver.s7diagram)
plays live from Studio's **Run** action or from `s7hw`. See its
[tuning and playback guide](../examples/sdr/FM_RECEIVER.md).

## Explicit activation and pacing

```sh
build-hardware/s7hw --check examples/hardware/audio_capture.json
build-hardware/s7hw --check examples/hardware/audio_playback.json
build-hardware/s7hw --check examples/sdr/sdr_receive.json

# Opt-in hardware operations:
build-hardware/s7hw --devices portaudio
build-hardware/s7hw --run examples/hardware/audio_capture.json --frames 480000
build-hardware/s7hw --run examples/hardware/audio_playback.json --frames 480000
```

`--check` compiles and validates the initial execution profile without resolving
providers or opening hardware. It cannot qualify device-specific capabilities.
`--devices` explicitly invokes provider discovery. PipeWire currently reports
only its policy-selected `default` target; obtain other node names/object.serial
selectors with `pw-dump`. PortAudio discovery reports host API, device name and
unstable enumeration index. PortAudio also accepts `name:<host>: <device>` using the exact label from `s7hw --devices portaudio`. Missing or ambiguous names fail during preparation. Soapy requires an explicit driver/device selector;
there is no default-first-radio selection.

`--run` explicitly prepares and activates capture, playback or RF transmission,
according to the element direction. Preparation can open devices and change
stopped RF controls; changes are not transactional. SIGINT/SIGTERM request
cancellation. Stream starts and transfers have a one-second deadline in this
runner; driver shutdown is not a hard real-time guarantee. The prepared report
includes `start_interruptible=supported|unsupported|unknown`. A backend that
has not returned 2 s after the first signal, or any backend on a second
signal, ends `s7hw` at once with `status=cancelled backend_returned=false` and
exit status 2, without releasing the backend (ADR-032). The final report separates graph
frames, accepted/delivered frames, terminal status and emergency output frames.

The `s7hw --run` report includes one row each for stream starts, capture reads,
playback writes and the final drain. Each returned call increments `calls`, including
short transfers. `timeouts` counts the provider's timeout status.
`late_returns` counts calls for which the owner regained control after the
supplied monotonic deadline, including a successful late return. If a playback
write returns success late, the run counts the accepted frames and stops with a
timeout, including on the final write.
`max_lateness_ns` is the largest positive difference, or zero if none was
observed. Partial writes and reads filling one array block share their
original deadline. Replay measures host scheduling during the current run.
A physical latency or device-period deadline requires its own measurement.

Studio's **Run** action uses the same device-paced runner for capture and audio
playback when the S7 hardware plugins are installed. Use the hardware's nominal
rate in **Run Configuration**. Use **Stop** to release the devices and **Run**
to start a new stream. SDR transmission requires the explicit `s7hw` command.

A capture run steps once per received frame and can feed slower graph domains
through explicit resamplers. It may also feed one `AudioSink` at the capture
rate divided by an integer greater than one. The audio provider must support
finite playback. It buffers complete playback frames and drains the accepted
frames on successful completion. Capture and playback keep independent hardware clocks.
The runner does not correct for clock drift. Its report includes the separate
number of frames accepted by the audio provider.

An equal-rate AudioSource and AudioSink select one backend and device and
require a provider with the single-session duplex capability. Capture drives
the graph, and a successful finite run drains the accepted output through
the backend. PortAudio opens one stream for both directions. Select a device
with both input and output at the requested rate. Its callback emits exactly
the playback `queue_frames` of startup silence before frame zero and fills
the unused part of the final device buffer with silence. On ALSA, where
PortAudio 19.7 discards queued output when a stream completes, the duplex
stream keeps playing silence until the host clock passes the final frames. The runner counts
graph output separately and faults on underrun.

PortAudio capture on ALSA, alone or in duplex, also checks the input
timestamps: each callback's `inputBufferAdcTime` against the line its frame
count predicts, as a median over 32 callbacks. A lasting shift of more than
32 frames between neighbouring windows, such as an input period that
PortAudio dropped without a flag, stops the run with ContinuityLost,
`native_error` 256, within two windows (85 ms at 64-frame callbacks). The median
absorbs the coarse pointer of USB devices; a zero or non-finite timestamp
turns the check off. It cannot see output-side gaps: on USB the output
timestamps wander by tens of frames from callback to callback. Other host
APIs keep PortAudio's status flags only. Their timestamps are not qualified
for this check, and S7 accepts the latency a host gives: on Windows, low
latency needs an ASIO driver, and WASAPI or MME latency is not a fault.

Native PipeWire duplex takes a PipeWire device, by `device.name`,
`object.serial` or id, or one of its nodes, in both elements. It refuses
the run unless the device has exactly one capture and one playback node and
both carry the same `clock.name`; otherwise PipeWire would resample one
direction. Most cards share one clock only in the Pro Audio profile. The two
streams join one node group, so one driver schedules both in each graph
cycle. Output starts with `queue_frames` of silence counted from the first
capture cycle. Every cycle must follow the previous one on the same driver at
the requested rate with a full-cycle buffer; otherwise the run stops with
ContinuityLost or InvalidConfiguration. `native_error` names the check:
1 skipped cycle, 2 driver xrun recovery, 3/6 no capture/playback buffer,
4 discontinuous capture buffer, 5 partial capture buffer, 7 playback size,
8 no clock position, 9 graph rate, 10 another driver, 11 server xrun.
For code 11 the session subscribes to the server profiler, as `pw-top` does,
and watches the xrun counters of the device's two nodes and its own two
stream nodes. A rise in a cycle that ends after the first capture cycle stops
the run, and a successful drain waits until the profiler has reported the
cycle after the final frames. A rise before capture only moves the baseline.
The detection arrives within a few milliseconds of the cycle, after its audio
has played. Without a server profiler the run proceeds and the backend
detail `pipewire.server_xrun_monitor` says `unavailable`. A continuity break that
the server does not count as an xrun is not detected; the AU02 loopback
still finds such steps ([open problem](OPEN_PROBLEMS.md#audio-device-path-continuity)). Native PipeWire duplex takes no options. Single-direction PipeWire streams apply the same cycle
check: a missed capture cycle is ContinuityLost (code 1) and a missed
playback cycle is an underrun under the `underrun` policy. See the
[duplex ownership contract](LOCAL_AUDIO_LOOP_DESIGN.md#10-au02-single-node-duplex-contract).

A playback-only run uses a single rate domain. Playback stages scalar graph
frames into bounded blocks and waits for device queue capacity. The graph
runs on its owning thread, paced by device input or playback capacity.

Standalone audio playback prefills its configured `queue_frames` before activation; SDR
providers prefill one block. A queue bound not divisible by `block_frames` uses
a shortened final prefill block. A finite run shorter than prefill activates
with its shorter available prefix. Standalone AudioSink runs require the stream’s
`FinitePlayback` capability. The runner declares the exact frame count before
activation and waits for native drain completion with the transfer timeout.
PortAudio returns `paComplete` and waits for the stream to become inactive.
For standalone ALSA output, S7 continues supplying silence until the host
clock reaches the scheduled end of the final audio buffer. PortAudio 19.7’s
[ALSA stop implementation](https://github.com/PortAudio/portaudio/blob/147dd722548358763a8b649b3e4b41dfffbcfbb6/src/hostapi/alsa/pa_linux_alsa.c#L3023-L3049)
drops pending PCM frames on stop. For standalone JACK output, a native xrun
on the first callback can predate the stream’s audio. Later native xruns and
an actual shortage of queued S7 samples follow the configured underrun policy. PipeWire queues the final buffer, requests a drain, and
waits for the drained event. The unused part of the final callback is silence
and contributes zero graph or emergency frames. Cancellation, a failed
transfer, or a drain timeout aborts the stream. The completion evidence is
at the backend boundary. Analog loopback requires a separate measurement.

Runs and streams are single-use. A fault, cancellation or completed run requires
a new graph/run/stream segment before resuming. A graph failure cannot roll back
already captured or emitted hardware samples. The boundary latches the existing
`on_step_failure()` notification so ordinary graph retry cannot consume/emit
replacement samples. Copying/moving a live boundary is disabled.

## Real-time priority

Hardware work asks for real-time scheduling; offline work never does. The
helper is `s7/realtime.hpp` in `s7hardware`.

| Thread | Asked for | Linux priority |
|---|---|---|
| Owner thread of a hardware run whose stream drives a device (audio, SDR), for the run's duration | `Run::execute` | 15 |
| PortAudio callback thread (Linux; Windows host APIs set their own) | from the first callback, by a helper thread | 18 |
| GStreamer streaming threads of live pipelines (GS-A2 audio, live video input) | on stream-status ENTER, restored on LEAVE | 18 |
| GStreamer's PipeWire loop thread (`pipewire-main-loop`) in those pipelines | once the pipeline runs | 18 |
| Native PipeWire data thread | by libpipewire itself (`libpipewire-module-rt`) | PipeWire's |

Both S7 priorities stay below the PipeWire and JACK servers' threads. A
provider marks a stream as device I/O with the backend detail
`s7.realtime=device`; fake and file-backed providers don't, so their runs stay
at normal scheduling.

On Linux S7 tries `SCHED_FIFO` directly (allowed with `RLIMIT_RTPRIO` or
`CAP_SYS_NICE`), then RealtimeKit on the system bus, then the desktop portal
(Flatpak). libdbus is loaded at run time, so it is not a build dependency.
RealtimeKit grants `SCHED_RR` and requires `RLIMIT_RTTIME`. S7 sets the hard
limit to RealtimeKit's maximum (200 ms on Ubuntu) and the soft limit to half
of that, and installs a `SIGXCPU` handler that drops every thread it promoted
back to normal scheduling. A thread that stops blocking therefore loses its
priority at the soft limit; without the handler the kernel would kill the
process. A thread that already runs a real-time policy (JACK) is left
unchanged. On Windows the calling thread joins MMCSS "Pro Audio" (`avrt`),
falling back to a raised thread priority; other platforms run at normal
priority.

A refusal is never an error. The run continues at normal priority and stderr
gets one line, for example `s7 realtime: PortAudio callback thread: not
granted (...); running at normal priority`. Each grant is reported the same
way. RealtimeKit limits each user to a burst of requests (25 per 20 s by
default) and one run makes up to six, so many runs started in quick
succession can be refused for a few seconds. `S7_REALTIME=off` disables
every request.

Measured effect on the BOMGE loopback:
- PortAudio duplex on `hw:2,0` at `64:128:128` (2026-12-14, alternating
  10 s runs): with S7's requests 3 of 3 runs passed at 9.92-9.94 ms; with
  `S7_REALTIME=off` all 3 stopped in their first 12 ms with an overflow or
  underflow fault. RealtimeKit granted priority 15 to the owner thread and 18
  to the callback thread.
- Native PipeWire: the owner thread ran at RealtimeKit priority 15 and
  PipeWire's `data-loop.0` at 20 (granted by libpipewire).
- GS-A2 (2026-12-13): with RealtimeKit priority applied from outside the
  process, GStreamer live duplex kept continuous audio in 9 of 10 runs
  instead of 5 of 10. With S7's own requests the owner, both streaming
  threads and the PipeWire loop thread were granted; the continuity repeat
  is pending.

## Elements and formats

`AudioSource`, `AudioSink`, `SdrSource`, and `SdrSink` use the common parameters:

| Parameter | Meaning |
| --- | --- |
| `type` | Explicit application S7 type (or normal graph type inference) |
| `backend`, `device` | Explicit provider and backend-scoped selector; no fallback |
| `channels` | Ordered unique channel IDs; one scalar port per channel |
| `frame_rate` | Reduced exact nominal rate `[numerator, denominator]` |
| `block_frames` | Maximum transfer block; default 256, limit 1,048,576 |
| `queue_frames` | Application handoff/prefill bound; default 4096, limit 16,777,216 |
| `options` | JSON object encoded as a string, with string-valued backend options |

Frames contain one complete real/complex value per selected channel. I/Q are
components of a complex channel, not separately scheduled ports. Channel count
is limited to 64 and a single admitted application queue to 256 MiB; backend/OS
queues are separate and may be unobservable. Option and selector sizes are also
bounded. The provider API transfers into caller-owned storage. Graph-side IQ capture
can use a bounded array lease as that storage.

Audio supports `F32` normalized application PCM (nominal [-1,1]), signed `I16`
and signed `I32` full-scale PCM. Channel IDs must initially be contiguous
zero-based positions (`["0"]`, `["0","1"]`, ...); arbitrary audio channel
remapping is rejected. Rates are integer nominal rates up to 768 kHz, subject
to backend support. Packed PCM24 is unsupported. Physical converter resolution,
OS conversion and server resampling are unknown unless independently qualified;
the adapters make no strict-native PCM guarantee. PortAudio uses its callback
status flags; PipeWire checks negotiated application parameters, buffer/chunk
bounds, discontinuity/corruption flags and stream disconnection.

PortAudio accepts an optional string-valued `latency_frames` in each
direction's `options`, for example `{"latency_frames":"96"}`. This is a
positive integer host-buffer latency request in frames at the nominal
sample rate. Omitting it uses the device's default low latency. The host
can round the request. Duplex runs report the input and output latency
readbacks in seconds. Set `block_frames` for the application transfer size
and the playback `queue_frames` for its startup lead independently.

PipeWire and PortAudio playback accept string-valued
`options.underrun="rebuffer"`. When audio runs short, the callback emits
silence and resumes once the queue holds at least half its capacity and enough
frames for the next callback, within the configured capacity. The runner counts
the silence separately as emergency output. The default `"fault"` policy ends
the run on underrun.

Native PipeWire capture accepts string-valued `options.capture_sink="true"`
to explicitly capture a sink monitor (`"false"` or omission selects ordinary
capture). It is rejected on playback. Explicit targets disable policy fallback;
streams disable movement and reconnection. Neutral `GAP`/`EMPTY` buffers become
zero-filled capture frames, while corrupted data and later discontinuities fault.

Soapy accepts `C32` as explicit `CF32` driver conversion. `CI12` and `CI16`
require driver-reported native `CS16` plus respectively full-scale 2048 or
32768 for every selected channel; a container-width name alone is insufficient.
CI12 values are range-checked. Driver channels use canonical zero-based integer
IDs; they do not establish that RF connectors exist. Supported stopped options
are `frequency_hz`, `bandwidth_hz`, `gain_db` and `antenna`, applied to all selected
channels. On receivers with selectable gain control, set `gain_mode` to `auto`
or `manual`. Automatic gain and `gain_db` are mutually exclusive.
Continuous settings (sample rate, frequency, bandwidth, gain) are realized at
the closest value the device supports and accepted
([ADR-028](../../doc/S7_Architectural_Decisions.md#adr-028)). For example, an
AD9361 tunes 100.1 MHz to 100,099,998 Hz and 2.4 MS/s to 2,399,998 S/s. The
descriptor reports `requested_<setting>` and the realized `<setting>` per
channel, plus `sample_rate_deviation_ppm`; `s7hw` prints them and Studio logs
the realized frequency and rate. The graph keeps its nominal rate as model
time. Discrete settings (`antenna`, `gain_mode`) must read back exactly, or
preparation fails. Receivers can still opt into a strict sample-rate check with
`rate_tolerance_ppm`. A transfer respects the driver's reported stream MTU when
available.

At completion, Stop, or Studio shutdown, the run deactivates and closes its
Soapy stream and releases the device. With libiio 0.24 or newer in the 0.x series,
the public `plutosdr` driver path also powers down both AD936x local oscillators,
disables the FPGA DDS outputs, and sets the transceiver to `alert`. Use a
device-specific `uri` or `hostname` in the Soapy selector. Starting an SDR run
on an idle PlutoSDR returns it to FDD for streaming. Cleanup is scoped to the
radio used by the run. For PlutoSDR reception, Studio's **Run Configuration** defaults
to **Set SDR to idle**. Choose **Keep SDR active with current settings** to
keep the radio configured and its oscillator on after the next run. Both choices release the
sample stream. With `s7hw --run`, use `--keep-sdr-active` to opt in for either
reception or transmission. On transmit, this keeps the TX oscillator on after
sample playback ends.

`Descriptor` records the accepted request, randomized session ID, segment and
configuration/timing revisions, startup prefill, amplitude interpretation and
available native/readback details. Conversion, resampling and timestamp support
use supported/unsupported/unknown values. Physical clock identity stays unknown.
Transfer frame positions are software-delivered/accepted positions, never hardware
counters. Soapy `HAS_TIME` carries driver-local time with unspecified epoch;
audio sample timestamps are not exposed by this first implementation. No arrival
timestamp is labeled as acquisition time or UTC.

### IQ vector capture

`SdrBlockSource` in the SDR element plugin publishes one `C32[block_frames]`
vector per graph step on `out`. Select one receive channel and set
`frame_rate` to the nominal RF sampling rate. `block_frames` defaults to 1024
and must match the consumer's vector length. For example, 2.4 MS/s and 1024
samples per block give a Studio model step rate of 2343.75 Hz. Connect the
output directly to `VectorPSD` with `components=1024` and then to Waterfall.
The physical sample rate can come from the provider readback.

The hardware runner fills a bounded writable lease across short device reads,
then seals and publishes the complete block. The sample window carries
software-delivered sample position and the physical rate when reported.
A capture fault or incomplete block ends the run and preserves the last
committed vector. Start a new run after changing the input device or tuning.

Use a single hardware boundary and a single block-rate domain for this profile.
Studio uses its existing device-paced hardware runner. With `s7hw --run`,
`--frames` counts RF samples and must be a multiple of `block_frames`.
In the result, `graph_frames` counts committed vector steps and
`transferred_frames` counts received RF samples, including any incomplete tail.

## C++ ownership and private extensions

Build a schema with `s7::audio::Source/Sink`, `s7::sdr::Source/Sink`, or registered
element factories. Compile normally, then construct
`s7::hardware::Run(graph, provider_resolver)` and explicitly call
`execute(frame_count, transfer_timeout, stop_token)`. The resolver returns a
provider instance; `Run` owns it and its prepared stream. `Run::cancel()` may
be called concurrently; lifecycle and transfer operations otherwise have one
owner. Stop/join any controller before destroying the run. Graph observation
still follows `NodeRuntime`'s stepping-thread rules.

An external provider links only the installed public SDK and its own dependency.
It exports `extern "C" s7::hardware::Provider*
s7_hardware_provider_v2(const char* backend)`, returning null for an unknown
backend. ABI v2 gives `Stream::do_start` a deadline and a stop token; a module
that exports only the v1 factory is refused and must be rebuilt. This is a C-named factory with the matching C++ SDK/compiler ABI,
not a compiler-independent C ABI. `ProviderModule` retains library code until
the last returned provider/stream is destroyed, and forwards cancellation.
Use the repeatable `--provider-library /absolute/path/to/provider.so` option
with `s7hw` or `s7runtime`. All three hosts, including Studio, also accept
`S7_HARDWARE_PROVIDER_PATH` with library paths separated by colons on Unix or
semicolons on Windows. Explicit CLI library paths are searched first. The host
supplies these paths independently of the graph.
Loading calls no device factory until the explicitly selected operation needs it.

On Linux, base stream start/read/write/stop hooks run inside `BackendCallGuard`
from `<s7/hardware_backend.hpp>`. It handles socket SIGPIPE without replacing
the process signal disposition, preserves the caller's mask/pending signal and
errno, and lets normal native errors reach the stream contract. Backend-owned
threads created within the scope inherit the blocked mask. Provider authors
must also guard socket-using preparation, discovery, cancellation and destruction
outside these hooks. The guard is a no-op elsewhere; other platforms need
separate qualification.

Public CI builds an external fake provider against an installed SDK. The private
AD936x implementation, its build instructions and device profiles remain outside
this repository. It uses generic public `SdrSource/SdrSink` elements, so private
element metadata is unnecessary in public packages.

## Verification and current limits

**USB interfaces.** Linux's `snd_usb_audio` plays a stream in low-latency
mode unless the stream is free-wheeling, and PipeWire 1.6 and PortAudio 19.7
never make it free-wheel. In that mode a late write leaves a gap on the USB
stream that no xrun counter shows: the device's output delay steps up by a
fraction of a period and stays there. On the BOMGE this happened within the
first 30 s of every 5-minute run with the mode on and never with it off
([evidence](performance/usb_lowlatency_ab_bomge_2026-12-14.json)). S7 cannot
switch it for PipeWire or PortAudio streams and cannot detect the gap without
a loopback cable. Where constant latency matters, set
`options snd_usb_audio lowlatency=0` in `/etc/modprobe.d/` (system-wide, a
module reload or reboot). With the mode off the probe's output delay was
about 3.7 ms (177 frames at 48 kHz) longer on this interface.

Automated tests exercise partial prefixes/writes, variable block sizes, scalar
Delay equivalence, graph failures, cancellation, overflow, underflow, emergency
silence, SPSC wrap/concurrency, offline/plugin loading and installed-SDK extension
lifetime. A registered fake Soapy driver exercises the actual Soapy adapter's
planar/interleaved mapping, timestamp validity, native-width evidence, error
latching and cleanup. No normal test discovers/opens physical devices.
Separate fake PortAudio and PipeWire C APIs exercise the production audio
adapters' negotiation, callbacks, status mapping, native buffer bounds and
cleanup without linking the real audio libraries. The terminal-prefix race
is covered by concurrent capture/drain stress. Native backend error codes are
retained when supplied; zero means unavailable or not applicable.

The initial modules have no duplex/shared-session execution, multiple hardware
boundaries, independent-clock matching, adaptive resampling, hardware timestamp
mapping, direct/borrowed buffer API, hot reconfiguration, drain/presentation
confirmation, queue telemetry UI, or Studio/network-service activation integration.
Those remain explicit extensions of the contract. Initial PortAudio/native
PipeWire and radio experiments are recorded separately; untested device/channel
combinations, full-rate continuity and physical coherence remain unqualified.

## Implementation verification, 2026-11-16

Observed host: Fedora 45, GCC 16.2.1, PortAudio v19 (Fedora 19.7.0-4),
PipeWire 1.6.11, SoapySDR 0.8.1. PortAudio development headers were installed
locally for this build. Automated tests used fake APIs/providers. Separately
authorized live experiments opened audio endpoints and radios; see the
[live report](HARDWARE_IO_LIVE_TESTS.md).

| Configuration | Result |
| --- | --- |
| Debug headless, all three backends explicitly ON, complete normal build | Passed |
| Hardware/audio/SDR, offline examples, plugin and installed-SDK checks plus existing rollback/rate-inference checks | 14/14 passed |
| ASan + UBSan + leak detection for the new modules and seven module/API/fake-driver tests | 7/7 passed; existing s7core linked from the installed SDK, not sanitizer-instrumented in this pass |
| Release with all three backends OFF and `PKG_CONFIG_EXECUTABLE=/bin/false` | Built; 7/7 profile/contract/SDK checks passed |
| Required PipeWire ON with pkg-config unavailable | Configuration failed with the expected missing-dependency diagnostic |
| Explicit PipeWire selection in the backend-disabled runner | Failed with the expected unavailable-backend diagnostic |
| Shell syntax and whitespace checks | Passed |

The normal build/check commands used the `/tmp/s7-hardware-build` build tree:

```sh
cmake -S . -B /tmp/s7-hardware-build -DS7_BUILD_STUDIO=OFF \
  -DS7_PORTAUDIO=ON -DS7_PIPEWIRE=ON -DS7_SOAPYSDR=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/s7-hardware-build --parallel 3
cmake --build /tmp/s7-hardware-build --target \
  s7hardware_smoke s7hardware_backend_signal_smoke s7hardware_plugin_smoke s7audio_smoke \
  s7audio_portaudio_smoke s7audio_pipewire_smoke s7sdr_smoke s7sdr_soapy_smoke \
  s7core_step_rollback_smoke s7core_rate_inference_smoke --parallel 3
ctest --test-dir /tmp/s7-hardware-build \
  -R 's7(hardware|audio|sdr)|s7core_(step_rollback|rate_inference)_smoke' --output-on-failure
cmake --install /tmp/s7-hardware-build --prefix /tmp/s7-hardware-sdk --component s7sdk
```

Native Windows/macOS execution and the updated AppDir packaging path remain
unqualified by this pass. Live measurements supplement automated checks without
extending their guarantees to all devices or full nominal-rate RF capture.

## H8 BR-A · Single-model F32 capture and replay

The [BR-A diagram](../examples/hardware/br-a/capture.s7diagram) reads two F32 channels at 48 kHz and writes the previous left sample minus half the current right sample to a text file. The delay starts at 0.25 on every run. The saved input has the logical selector `unbound/br-a-input`. The execution host binds its two endpoint fields in memory. Both modes compile the same processing elements, connections, rate and initial state.

| Owner | Interface and responsibility |
| --- | --- |
| Device or file adapter | `hardware::Provider::prepare(Request)` and `Stream::read` return the admitted descriptor, a valid interleaved frame prefix, status, optional timestamp and native error. The file adapter has no device discovery or playback. |
| Execution host | `s7hw` selects the input, owns preparation and bounded activation, and can record the provider's transfers. `hardware::Run` steps the model once per admitted sample frame, including valid prefixes on terminal transfers. |
| Processing model | The saved `AudioSource` ports carry two F32 scalars into an ordinary causal graph. The model owns the delay and the channel arithmetic. The exported sample index is a model position. |

Run these commands in a writable scratch directory, using absolute paths for `graph` and `fixture`. The fixture is [stereo.json](../examples/hardware/br-a/stereo.json). The first command validates the source contract without starting a driver. The second reads only the recording and writes `processed.dat`.

```sh
s7hw --check "$graph" --replay-audio "$fixture"
s7hw --run "$graph" --replay-audio "$fixture" --frames 11
```

For an opt-in physical capture, select the named input device and check its graph profile offline first. Only the explicit run prepares and starts capture. A recording requires a new output file. Replaying it uses the original diagram with a fresh delay state.

```sh
s7hw --check "$graph" --audio-input portaudio "$device_selector"
s7hw --run "$graph" --audio-input portaudio "$device_selector" --frames 4800 --record-audio captured.json
s7hw --run "$graph" --replay-audio captured.json --frames 4800
```

**Recording contract.** Version 1 of `s7.audio_capture` stores a single finite segment, its stream ID, source backend/device, clock domain, ordered channel names, rational frame rate and finite interleaved F32 samples. A chunk carries its first software-delivered frame position, transfer status and native error. An optional timestamp applies to its first frame and carries the provider's domain and origin. If a replay read splits the chunk, subsequent subdivisions have no timestamp. An empty clock or absent timestamp means unknown. Software positions give no evidence of physical sample loss before delivery. Start a new recording for a new session or segment. A reported discontinuity terminates the current one.

The host accepts bounded JSON captures up to 4 MiB. Recording serializes on the worker and adds overhead. This profile is for finite numerical comparisons. Capture-only replay rejects additional hardware boundaries and external provider modules. Requesting frames past the recording raises an error after the valid prefix. A failed transfer preserves its valid prefix and native error. A malformed capture, an incompatible channel order/rate, or an unavailable input produces an explicit error.

**Development evidence.** On native Fedora 45, the eleven-frame stereo fixture produced 0.375, 0.4375 and −1 for the first three model outputs and exactly zero for the last. All eleven matched the independent channel/delay calculation. The second regression used an independently built SDK provider, recorded its 3/3/3/2-frame transfers, then replayed them without loading the provider. Both exports were byte-identical and matched their independent sample oracle. The regressions cover disconnection, overflow, continuity loss, cancellation, timeout, rate/channel mismatch, finite stop, missing file and attempted playback. Both checks passed with a relocated native Linux install and with the Windows cross-build under Wine. The Windows path creates a new destination exclusively, including when the output is on a Wine-mapped filesystem. Reproduce the native checks with the command below.

On 2026-12-14, native PipeWire captured 4,800 stereo F32 frames from the
BOMGE Pro Audio source at 48 kHz, in 38 transfers. The saved diagram uses a
128-frame block and a 1,024-frame capture queue. The 16-frame queue used
for the original file fixture overflowed on the device. A separate replay
regression still splits the file fixture's timestamped chunk into four-frame
reads. The live and replay `processed.dat` exports matched byte for byte
and agreed sample by sample with the independent calculation, including the
initial delay state. The capture backend did not report a clock domain or
hardware timestamp. Repeat this physical test on the release candidate.

```sh
ctest --test-dir build-release -R '^s7hardware_audio_(capture_replay|sdk_capture)$' --output-on-failure
```

## H8 BR-S · Recorded complex I/Q

The [saved receiver](../examples/hardware/br-s/receive.s7diagram) computes y[n] = x[n] − 0.5 x[n−1], starting with zero history. It exports sample index, real component and imaginary component to `received.dat`. File replay and external receive providers use the same graph and initial conditions. The host accepts a single C32 `SdrSource` in this profile. Playback and TX boundaries fail validation before device resolution.

The [eleven-frame recording](../examples/hardware/br-s/received.json) uses signed 12-bit reference codes divided by 2048. Its first complex input and output are (0.99951171875, −1). The second output is (−0.498291015625, 0.50537109375). All components, including the final partial read, are compared with independent complex arithmetic. The SDK regression captures a second sequence from a separately built receive provider, preserves its requested settings and reported values, then replays it without loading the provider. Both exports must match byte for byte.

Run the file check in a writable directory with absolute paths for `graph` and `recording`.

```sh
s7hw --check "$graph" --replay-iq "$recording"
s7hw --run "$graph" --replay-iq "$recording" --frames 11
```

The finite `s7.iq_capture` version 1 format shares BR-A's 4 MiB bound and transfer status rules. Each hardware frame contains one float I followed by one float Q per channel, in the listed channel order. Values are stored at application scale. The header records the amplitude convention, provider-reported native format, requested options and available per-channel readbacks. Empty native-format or clock fields mean unknown. A device's actual tuning, sample rate or gain may differ from the requested value. Missing readbacks remain absent. A timestamp preserves its original domain and origin on the corresponding first frame. A partial read never invents a new timestamp. Software position counts delivered frames. Reported continuity loss stops the segment after its valid prefix.

For an explicitly selected physical receiver, `s7hw --check "$graph" --iq-input soapy "$device_selector"` validates the graph offline. The finite capture form is `s7hw --run "$graph" --iq-input soapy "$device_selector" --frames 4096 --record-iq capture.json`. The saved example requests 100 MHz center frequency and 1.5 MHz bandwidth at a nominal 2.4 MS/s. Use the recorded transfer status, channel readbacks, timing provenance and accepted frame count when assessing a physical run.

The Linux development checks exercise C32 file replay, SDK-provider capture, synthetic SoapySDR readbacks, settings and channel mismatches, truncated I/Q pairs, continuity loss, end of segment and attempted output endpoints.

```sh
ctest --test-dir build-release -R '^s7(hardware_iq_(capture_replay|sdk_capture)|sdr_soapy_smoke)$' --output-on-failure
```
