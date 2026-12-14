# S7 Open Problems

Status: living document of unsolved problems. Update items in place; remove
them when resolved (Git history keeps the record). Release scope and order are
in the [0.2.0 work plan](RELEASE_0.2.0_WORKPLAN.md) and the
[roadmap](RELEASE_ROADMAP.md); the longer backlog is in
[DEVELOPMENT_PLAN.md](DEVELOPMENT_PLAN.md).

## Audio gap concealment

**Open.** Provide an explicit diagram element for applications that choose
continuous playback through a late or missing block. Expose the gap to the
element, count concealed frames and discarded late frames, and report buffer
depth. Define measurable click and transition limits and verify them on hold,
fade to silence and return to real samples. The qualified strict profile stops
at the first unavailable frame. [L2 design](LOCAL_AUDIO_LOOP_DESIGN.md#9-decisions-maintainer)

## Audio device-path continuity

**Open.** The [AU02 analog loopback](HARDWARE_IO_LIVE_TESTS.md#au02-analog-loopback-on-the-bomge-interface)
found delay steps that no backend reported:

- PortAudio duplex steps silently on two routes. Saved PortAudio-only
  recordings (no S7) of 2026-12-12 separate them:
  - Through PipeWire's ALSA plugin, each step (+128, +64, +78 frames) is a
    lasting shift of the input timestamps: an input-side drop, as PortAudio
    19.7's ALSA full-duplex code makes when playback is not ready
    (`paNeverDropInput` needs unspecified callback sizes). S7 now detects
    these on ALSA (`native_error` 256); the check found all three and
    raised nothing in clean recordings or in six live S7 runs on `hw:2,0`.
  - Directly on `hw:2,0`, the input timestamps never shift; the +132 to
    +141 frame steps are on the output side. PortAudio also leaves the
    kernel's USB low-latency playback mode on (its stop threshold is the
    buffer size), so these are probably the USB gaps described below. They
    remain undetected: two of the six live runs stepped.
  PortAudio stays a supported backend (the fallback without PipeWire and
  the Windows and macOS route). Its timestamp check on other hosts awaits
  measurements there.
- Native PipeWire duplex checks every graph cycle and, through the server
  profiler, the xrun counters of the device and stream nodes (code 11).
  Some runs still step by +55 to +75 frames with no xrun counted. The cause
  is open. Measured on 2026-12-12 at 64:128:
  - 2 of 27 runs stepped with no other client attached, 5 of 11 with a
    `pw-profiler -J` recorder attached; `pw-top` attached made no
    difference (0 steps in 8 runs either way).
  - It is not PipeWire's follower resync, as first assumed from
    [`alsa-pcm.c`](https://gitlab.freedesktop.org/pipewire/pipewire/-/blob/master/spa/plugins/alsa/alsa-pcm.c):
    with INFO logging the server logged only the startup resync, and a
    resync on a high delay rewinds, which would shorten the delay rather
    than lengthen it.
  - The device alone does not step: `aplay` and `arecord` on `hw:2,0`
    (default and 64/256-frame buffers) held a constant offset over six
    20 s runs.
  - The profiler's playback-node delay does not identify steps: it changed
    by about 64 frames at three steps, but also in two runs without a step,
    and not at one step.
- On 2026-12-14 the BOMGE was moved during a free-wheeling raw ALSA run and
  lost its USB connection for a moment (kernel: disconnect, re-enumeration,
  `err -71`, "clock source is not valid"). Afterwards low-latency streams
  were clean again (constant delay), but free-wheeling streams reported a
  playback underrun almost every period and a delay wandering by up to 420
  frames. The cause is open; the A/B above ran before the disconnect.
- On 2026-12-12, later in the day, all 16 runs at 32:64 and 64:256 returned the reference
  marker distorted on the direct loop (correlation 0.04–0.44, delay
  wandering by up to 250 frames within a run). S7 reported `status=ok` for
  12 of them and code 11 for 4. The same profiles had worked that morning,
  and five alternating runs a few minutes later were clean again.
- Both symptoms are below S7, most likely in the kernel's USB audio
  playback. The corrupted recordings hold 60–66 frames of real analog
  silence (ADC noise, not zeros) every 384 frames, with the content around
  each gap delayed or skipped; each step is one such gap. A review of the
  duplex session and its rings found no S7 defect that could produce
  either. `snd_usb_audio` runs this card in low-latency playback mode
  (`/sys/module/snd_usb_audio/parameters/lowlatency` is `Y`), because
  PipeWire 1.6.2 never sets the free-wheeling stop threshold that turns it
  off (`alsa-pcm.c`, `#if 0` block in its sw_params setup). In that mode a
  transfer finding no data is held back
  ([`sound/usb/pcm.c`](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/sound/usb/pcm.c)),
  the device plays silence, and nothing reports an xrun. PipeWire runs the
  card in IRQ mode with headroom 0 and a 3 × 64-frame ring, so the margin
  is one cycle.
- Confirmed on 2026-12-14 without root: the driver chooses low-latency
  playback per stream (`lowlatency_playback_available`: off when the stop
  threshold exceeds the buffer size), so a raw ALSA duplex loop on `hw:2,0`
  can switch it alone ([`alsa_lowlatency_probe.c`](../tools/hardware/alsa_lowlatency_probe.c),
  256-frame period, 512-frame buffer, alternating):
  - low-latency on (stop threshold = buffer, as PipeWire and PortAudio set
    it): 1 of 8 30 s runs and 3 of 3 5-minute runs stepped silently, by
    +132 to +144 frames, 12-30 s after the start;
  - low-latency off (free-wheeling): 0 of 8 and 0 of 3 stepped, and the
    start delay was the same in every run (1180-1181 frames, one run 1133),
    where low-latency on started anywhere from 957 to 1005.
  The steps come from the kernel's low-latency playback mode, below PipeWire
  and PortAudio. The mechanism in `sound/usb/pcm.c`: in that mode a URB
  carries only frames already written; if a write arrives after every
  in-flight URB has completed, the isochronous stream stops until the next
  write, the device plays a gap, and ALSA's pointers never show an xrun.
  [Evidence](performance/usb_lowlatency_ab_bomge_2026-12-14.json).
  Remedies are outside S7: `options snd_usb_audio lowlatency=0` (system-wide,
  needs root and a module reload), or a PipeWire change that sets the
  free-wheeling stop threshold (the call is still `#if 0` on PipeWire
  master, 2026-12-14). PortAudio has no API for it.
- S7 cannot detect these gaps without a loopback cable. Two attempts
  failed on 2026-12-12: the profiler's playback-node delay (above), and the
  difference between the playback and capture `hw_ptr` in
  `/proc/asound/card2/pcm0{p,c}/sub0/status`, which missed a step and
  moved by 24–66 frames in runs without one.
- Short runs showed the failures only at 32- and 64-frame graph cycles, but
  5-minute runs on 2026-12-13 found the same signature at 256-frame cycles:
  native PipeWire `256:512` stepped silently by +68 frames once, within the
  first 2-13 s, in 3 of 5 normal-load runs, then held steady for the rest of
  the run. This blocks AU02 qualification on the BOMGE at stock settings
  ([evidence](performance/au02_native_qualification_bomge_2026-12-13.json)).
  The cause is now confirmed (above); a USB interface in the kernel's
  low-latency playback mode is a known device-path limitation, not an S7
  qualification.
- In the same 5-minute runs under 16 nice-19 CPU workers, all 3 native runs
  stopped explicitly with code 11 (a PipeWire server xrun on the BOMGE
  nodes) after 30-180 s.
- The PipeWire device path through the BOMGE in Pro Audio mode is 797 frames
  against 349 through `hw:2,0`. Measure node period and headroom settings.
- GStreamer live duplex (GS-A2, `pipewiresrc`/`pipewiresink`): `pipewiresink`
  plays silence, unreported, when its queue is empty at a cycle (PipeWire
  1.6.2 `stream.c` and `audioconvert.c`), and its interface shows neither its
  queue nor when it takes a buffer. S7 watches each buffer's lead at the
  sink's input against its first-quarter-second baseline, and takes the new
  lead as its baseline after each report, so one gap is one warning. A gap
  during the first quarter second, or a dip smaller than a quarter cycle, is
  not reported.
- In the original GS-A2 run with a 256-frame cycle and 512-frame queue on
  the BOMGE (2026-12-13), native PipeWire duplex kept continuous audio in
  10 of 10 runs (5 under 16 nice-19 CPU workers), while GStreamer did in 5 of
  10. Every broken GStreamer run was flagged; 4 continuous runs were also
  flagged. Two kinds of loss were seen:
  - playback gaps (an in-to-out step or lost marker) even at normal load,
    with capture intact;
  - under stress, capture cycles lost inside PipeWire (timestamps advancing
    faster than frames; up to 17% of a run in earlier batches). Capture
    buffers were all one cycle long and every playback push was one cycle,
    so buffer sizing is ruled out.
  The cause is mostly thread scheduling: `pipewiresrc` and `pipewiresink`
  hand buffers to ordinary-priority GStreamer streaming threads, while native
  duplex works on PipeWire's real-time thread. With every `s7hw` thread
  promoted through RealtimeKit (`--rtkit-priority 10`), GStreamer kept
  continuous audio in 9 of 10 runs instead of 5 of 10; the one loss (capture,
  under stress) was flagged. S7 now requests real-time priority itself for
  every hardware thread (`docs/HARDWARE_IO.md`, "Real-time priority"),
  including GStreamer's streaming and PipeWire loop threads. The subsequent
  [BOMGE trial](RELEASE_0.3.0_GSTREAMER.md) corrected how the provider queues
  the requested startup silence and distinguishes estimated deadline misses
  from measured output loss. Stock-device continuity and the estimator's
  limited visibility into PipeWire remain open.
  Evidence: `docs/performance/gs_a2_native_comparison_bomge_2026-12-13.json`.

Verification: repeated analog loopback runs with `pw-top` error counters,
plus a fake-API test for each new detection.
[Ardour ALSA backend](https://github.com/Ardour/ardour/tree/master/libs/backends/alsa)

## Coordinated same-stream recovery

**Open.** Let the producer and consumer restart a faulted frame stream using
its existing stream ID. Both endpoints must agree on a fresh segment and its
starting sequence. Verify repeated recoveries, rejection of stale packets,
bounded retirement of old segment state, and the first sample of each new
segment against a reference. The existing restart test uses fresh stream IDs.
[Frame transport contract](FRAME_TRANSPORT.md)

## Live SDR and audio performance

The FM receiver at 672 kS/s sustains 48 kHz stereo on the tested LAN radios.
Further optimization remains open. Profile the device reads, scalar graph
scheduling, resampling and audio callbacks separately. Evaluate block-oriented
processing and overlapping capture with graph execution while preserving
causal ordering, bounded queues and explicit continuity reporting.

GNU Radio limits each scheduling call by available buffer space and a work
size cap, and its rational resampler uses a polyphase FIR; use these as
references when measuring scalar dispatch and resampling cost. Any batching
experiment must preserve sample order, filter state and the causal execution
semantics across block boundaries.
[GNU Radio block executor](https://github.com/gnuradio/gnuradio/blob/main/gnuradio-runtime/lib/block_executor.cc#L245),
[GNU Radio rational resampler](https://wiki.gnuradio.org/index.php/Rational_Resampler).

SDRangel's broadcast FM sink stages stereo frames before writing them to an
audio FIFO. S7 already has a bounded playback queue; measure whether changing
the transfer size at the device boundary reduces wakeups, and record queue
occupancy and short transfers alongside underruns.
[SDRangel broadcast FM sink](https://github.com/f4exb/sdrangel/blob/master/plugins/channelrx/demodbfm/bfmdemodsink.cpp#L208-L224).

Use the [FM receiver](../examples/sdr/FM_RECEIVER.md) for matched Studio and
headless runs on the same release build, radio and audio device: realized
rates, CPU time per second of audio, graph headroom, underruns, stop latency,
and queue occupancy over a longer run to expose RF/audio clock drift. See the
[performance plan](SIMULATION_OBSERVATION_PERFORMANCE_PLAN.md#wp5--hardware-bound-fixes-h2-h3-h4-h5).

## Studio

- **Mixed observer/full-viewer UI latency gate.** With 12 observers, four dock
  previews and four full viewers, the UI timer gap target (250 ms) was not met
  reliably on the original qualification host. Plot renders are now paced,
  dock previews capped at 10 fps and status text at 10 Hz; on a faster host
  the maximum gap fell to 82 ms and on an emulated slow host (4 CPUs, 2 GHz) to
  201 ms. The gate has not been re-run on the original host. These are
  software-rendered UI measurements, not runtime throughput.
- **Live observer rebinding.** Observation bindings are fixed per run. The
  maintainer wants observers to change sources during execution: a
  non-invasive subscription update at an acknowledged causal step boundary,
  with binding generations, continuity markers and stale-work rejection;
  decide how new taps appear without restarting the graph, how missing or
  incompatible sources are reported, and whether recording starts a new
  segment. This is observation reconfiguration, not live editing of the
  functional graph.
- **ST-012 — mouse-grab warnings under Wayland.** Launching `s7studio` from a
  terminal prints `This plugin supports grabbing the mouse only for popup
  windows` twice (from `libQt6WaylandClient`). No explicit grab call exists in
  Studio or vendored UI code; the originating widget is unknown and the report
  is not independently reproduced. Trace both call stacks under Wayland and fix
  the cause in project code; do not suppress Qt warnings.
- **ST-016 — low-contrast labels with a light application palette.** Some
  Live Oscilloscope labels (Position, Gain ×, timebase title, channel name,
  hover text) render dark on the dark instrument background with a light
  synthetic palette. Trace the child-label palette source; acceptance is
  readable contrast in both synthetic palettes and the desktop theme.
- **Bulk observation work is synchronous.** Projection, export and import of
  large recordings run on the UI thread and may wait for storage I/O. Measure
  the supported envelope (rate, duration, channels, disk use, UI latency) and
  move bulk operations off the UI thread without changing execution.
- **Preview limits page.** Studio's Help → Preview limits shows the
  [0.2.0 candidate notes](RELEASE_0.2.0_NOTES.md) (since `v0.2.0-rc1`); turn
  them into final release notes with the qualification results before 0.2.0.

## Validation and CI

- CI (`.github/workflows/ci.yml`) builds and tests headless Release on one
  compiler only. Not covered: a Studio build and the GUI suite, Debug and
  sanitizer builds (`-DS7_SANITIZE=...` exists), a second compiler (a GCC 16
  Release miscompile was found locally), the Windows cross build, the Python
  and Java node tests, and tests that exit with the skip code.
- Cross-language conformance is not enforced: the wire, frame and control
  fixtures exist in C++, Python and Java, but nothing requires the Python and
  Java checks to pass.
- No targeted concurrency audit or deterministic stress suite covers graph
  replacement, stream ownership, endpoint shutdown and the Studio worker/UI
  handoff; existing tests are smoke-level.
- `s7studio_window_lifecycle` (`closeAndDestruct(destruct-paused)`) and `s7studio_live_oscilloscope` failed once each under heavy host load (load average 30+ on 16 cores) and pass in isolation; diagnose their timing assumptions before treating them as flaky.
- Two-node integration (`s7_two_node_deployment`) covers deployment, a restart
  gap and recovery; clean standalone shutdown and multi-cycle restart remain
  untested.

## Simulation and rate domains

- **Feedback across rate domains** is rejected. Allowing a loop through two
  resamplers needs analysis of causal memory at the rate boundary, of the
  latency the interpolation and anti-aliasing filters add inside the loop, and
  of stability. A feed-forward round trip such as oversampling
  (48 → 192 → 48 kHz) is no longer refused: ADR-033 (2026-12-08) divides a
  rate into domains by round-trip depth and interleaves their samples.
- **Oversampling between audio devices.** A hardware run requires every
  domain downstream of capture to be no faster than capture
  (`s7hardware/src/hardware.cpp`), so AU06's 192 kHz stage runs only offline.
- **All-or-nothing across rate domains.** A fault partway through a run step
  leaves domains that completed their samples advanced (ADR-021 holds per
  domain step; retry exactness per ADR-029). Decide whether whole-run-step
  atomicity is needed before relying on faults in multi-rate graphs.
- **Hardware clock domains (0.3.0).** Device rates differ from nominal and
  drift against UTC and each other: master clock choice, pacing a node by a
  device clock, ratio-tracking resampling, network audio latency/jitter/loss
  and start alignment. See [§8.4](../../doc/S7_Sample_Rate_Model.md#84-not-covered-hardware-clock-domains)
  and the [audio/compression research](../../doc/S7_Audio_and_Frame_Compression_Research.md).
- **Numerical methods.** The production integrators and their limits are in
  [INTEGRATORS.md](INTEGRATORS.md), [COUPLED_INTEGRATION.md](COUPLED_INTEGRATION.md)
  and the [validation matrix](NUMERICAL_VALIDATION_MATRIX.md). Open: stiff
  systems, long-run chaotic agreement beyond the documented budgets, the full
  nonlinear double pendulum and higher-order symplectic methods. Forward Euler
  on marginally stable systems drifts by design (step matrix modulus
  `sqrt(1+dt²)`); that is not a defect.

## Distributed execution

- **Cross-node feedback** ([ADR-027](../../doc/S7_Architectural_Decisions.md#adr-027),
  [guide](DISTRIBUTED_CAUSAL_SCHEDULE.md)): real-loop qualification, broader
  fan-out, bounded resources, revision/failure behavior, multi-rate
  distributed graphs and coupled numerical regions across nodes remain open.
- Streams are not relayed through other nodes; relay identity, buffering,
  latency and failure propagation need specifying first.
- Over plain WebSocket, node identity is only a claim (`S7-Node` header); only
  mTLS deployments are authorized.
- No remote observation; it needs an explicit network/data contract that
  keeps observation non-invasive.

## Production readiness

- **No production credential lifecycle:** enrollment authority, certificate
  profiles and role OIDs (the control-node key purpose is a development
  placeholder, `2.25.…`), rotation/revocation, key protection, bootstrap trust
  and recovery after losing the control Studio are undefined. Test
  certificates are fixtures only.
- **No independent security review** of TLS setup, certificate parsing and
  authorization, plugin loading, file/path handling, canonical JSON/digest
  validation or deployment persistence.
- **No operational limits or runbook:** maximum graph/schema/library size,
  plugin trust policy, stream buffer sizing, state backup/restore, disk-full
  behavior, service supervision and upgrades are unspecified.
- **Crash recovery is out of scope so far:** a process crash faults its
  streams and loses unacknowledged in-memory data; `RECOVER_STREAM` continues
  without it. Decide whether durable recovery is ever in scope, and surface
  the limit consistently in CLI, Studio and docs.
- No snapshot/restore; element-state serialization needs a validation
  contract first (this also bounds exact retry, ADR-029).
- Windows binaries are cross-built and tested only under Wine, not on native
  Windows; a Windows node's clock is never treated as synchronized without
  `clock.assume_synchronized`.

## Video

The frame-oriented direction is in [VIDEO_IO_FRAME_DESIGN.md](VIDEO_IO_FRAME_DESIGN.md)
and the Full HD baseline in [VIDEO_IO_FULL_HD.md](VIDEO_IO_FULL_HD.md). Frame
ownership/publication, media session and transport contracts, native capture
providers and native Windows display remain open.

## Code structure

- Large multi-responsibility files: `s7studio/src/main_window.cpp`,
  `s7transport/src/transport.cpp`, `s7runtime/src/control_plane.cpp`,
  `s7runtime/src/runtime_service.cpp`, and the GUI test
  `s7studio/tests/gui/workflows_test.cpp`. Run probe planning in
  `MainWindow::currentRunProbes` is model logic without a headless test, and
  about 1000 lines of `s7studio/src/main.cpp` are self-check modes shipped in
  the product binary.
- Schema-backed element libraries are plain JSON; decide whether an archive
  format is still wanted before building one.
- `SOURCE_TIME` is carried and checked, but no element produces it yet.
