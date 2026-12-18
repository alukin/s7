<!--
SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
-->
# s7gstreamer: opt-in GStreamer media adapters

This separate plugin library connects saved S7 graphs to GStreamer 1.x pipelines
for 0.3.0 gate H6 ([contract](../docs/RELEASE_0.3.0_GSTREAMER.md)). It is built
against the installed 0.3 S7 SDK using the adapter sources and the GStreamer
development packages. Live duplex also uses the SDK's optional PipeWire
support and the PipeWire development package. Native Linux packages include
the adapters and recommend their runtime libraries and base and PipeWire plugins.

| Artifact | Role |
| --- | --- |
| `lib/s7/providers/libs7gstreamer-provider.so` | Hardware provider module, ABI v2, backend `gstreamer`. Saved `AudioSource`/`AudioSink` boundaries run through `hardware::Run` (GS-A1). |
| `bin/s7gst-video` | Whole-frame host. It binds a GStreamer frame reader to a saved `PackedFrameSource` model and sends the model's Gray8 output to a GStreamer sink (GS-V1). |

## Build and test

```sh
tools/install_deps_ubuntu.sh            # or install_deps_fedora.sh; --no-gstreamer opts out
cmake --build build --target build-tests
ctest --test-dir build -R s7gstreamer_sdk_smoke --output-on-failure
```

`tools/test_gstreamer_sdk.sh BUILD SOURCE WORK` installs the SDK from `BUILD`,
builds `s7video` when FFmpeg is present, and builds this project from an
isolated copy of its sources. Its smoke checks use offline fixtures. The
script exits 77 when GStreamer development packages are missing.

The Linux dependency installers include the camera and GL preview plugins.
For a manual camera or PipeWire check, verify the installed elements first.

```sh
gst-inspect-1.0 --exists v4l2src
gst-inspect-1.0 --exists glimagesink
gst-inspect-1.0 --exists pipewiresrc
gst-inspect-1.0 --exists pipewiresink
```

## Audio: saved diagrams with backend `gstreamer`

Each endpoint names a pipeline *fragment* in gst-launch syntax in its
`options` JSON:

```json
"backend": "gstreamer", "device": "gs-a1",
"options": "{\"pipeline\":\"filesrc location=in.s16 ! rawaudioparse use-sink-caps=false format=pcm pcm-format=s16le sample-rate=48000 num-channels=2\"}"
```

The provider builds `<capture fragment> ! capsfilter ! appsink` and
`appsrc ! <playback fragment>`. The capsfilter fixes the exact application
format. The format is interleaved S16/S32/F32 at the boundary's integral rate,
with channels `"0".."n-1"` in interleaved order. A source that produces any
other format, rate or channel count fails negotiation. The error is
reported as `unsupported`. Nothing is converted silently.

```sh
cd s7gstreamer/examples   # the saved diagrams use paths relative to the working directory
s7hw --run gs_a1_identity.s7diagram --frames 17 --provider-library <prefix>/lib/s7/providers/libs7gstreamer-provider.so
```

For Studio, set `S7_HARDWARE_PROVIDER_PATH` to the installed provider's
absolute path before starting `s7studio`. Open the saved diagram and select
Run with the graph's rate and the fixture's duration. Studio opens and
validates the diagram without loading the provider or activating a device.
An explicit run reports a missing provider when the variable is unset or the
module cannot be loaded. The configured path belongs to the host environment.

- **Activation.** Preparing parses and links the fragments without a state
  change. Pipelines start during device-paced execution. `s7hw --check`
  validates the graph and hardware profile before any provider is loaded.
- **Permitted elements.** Fragments may name file, raw-parser,
  deterministic test-source and explicitly named device elements. The list
  is in `src/gst_common.cpp`. Decoders, `auto*` choosers and nested bins are
  refused. `audioconvert`/`audioresample` require the option
  `"allow_conversion":"true"`; the descriptor then reports them.
- **Clock.** In a duplex session with a finite source, the source sample
  index is the software clock. The source is paced only by captured frames,
  and playback receives them with backpressure. Live sources may be used in
  simplex sessions.
- **Live duplex (GS-A2, Linux with PipeWire).** The one live profile is a
  capture pipeline of exactly one `pipewiresrc` and a playback pipeline of
  exactly one `pipewiresink`. Before any stream connects, the provider reads
  the PipeWire registry: the request's `device` (a PipeWire device, or one of
  its nodes) must have one capture and one playback node, the elements'
  `target-object` values must name those nodes, and both nodes must report one
  `clock.name`. Most cards do only in the Pro Audio profile. Also refused:
  `slave-method=resample`, a non-default sink `mode`, `resend-last`,
  `keepalive-time`, `autoconnect=false`, the deprecated `path`, and a playback
  queue shorter than a capture block. Both streams use a private PipeWire
  node group and refuse fallback, automatic moves, reconnects and channel
  remixing. The sink runs with `sync=false` and capture
  paces the graph. Playback output goes out once per capture buffer, and the
  provider queues `queue_frames` of startup silence before the first graph
  output. The drain accounts for the queued silence and the accepted output.
- **Live continuity (`"xrun"`: `"warn"`, the default, or `"fault"`).**
  Capture checks buffer flags, clock-lost, and buffer timestamps against the
  frame count (32-buffer median windows). `pipewiresink` plays silence,
  unreported, when it runs dry, so playback watches each buffer's lead as the
  sink receives it and reports a dip below its first-quarter-second baseline
  by more than the largest of 0.5 ms, a quarter cycle, four times the measured
  jitter and the estimated startup reserve still queued at the first graph
  buffer. It then takes the new lead as its baseline. `warn` logs possible playback gaps with the buffer's
  frame position and summarizes all warnings. The estimated gaps are separate
  from the count of emergency output generated by S7. At stop the provider
  also prints the capture buffer sizes, the rate
  the capture timestamps imply, and the playback push sizes; `fault` stops the run (ContinuityLost on capture, Underflow
  on playback). The playback check is a heuristic: see
  [open problems](../docs/OPEN_PROBLEMS.md#audio-device-path-continuity).
- **Real-time priority.** Live pipelines (GS-A2 audio, live video input) ask
  for real-time priority on each GStreamer streaming thread when it starts and
  give it back when it leaves, and on the PipeWire loop thread that
  `pipewiresrc` and `pipewiresink` use. Refusals print one line and the run
  continues; see [Real-time priority](../docs/HARDWARE_IO.md#real-time-priority).
- **Bounds and timing.** The appsink queues at most `queue_frames` frames
  and the appsrc at most `queue_frames` frames of bytes. A read retains at
  most one partially consumed buffer. Playback buffers are stamped from the
  accepted sample position. Capture transfers carry buffer PTS in domain
  `gstreamer-buffer-pts`, which is segment time and not ADC time.
- **Faults.** A caps change, a flagged or offset gap, or a payload that is not
  a whole number of frames is a fault. End of stream before the requested
  frames returns `disconnected`. A drain succeeds only on downstream EOS
  after the last accepted frame.

## Video: `s7gst-video`

```sh
cd s7video/examples
s7gst-video --plugin <prefix>/lib/s7/plugins/libs7video-elements.so --diagram br_v.s7diagram \
  --source file --output crop --frames 5 \
  --input 'filesrc location=br_v.rgb ! rawvideoparse format=rgb width=5 height=3 framerate=25/1 plane-strides=<16>' \
  --sink 'filesink location=/tmp/out.gray'
```

The input must deliver the `PackedFrameSource` format (`RGB` or `YUY2`),
geometry and frame rate exactly. YUY2 must declare limited 16–235 range,
for example with `colorimetry=bt601`. The bridge accepts GstVideoMeta. It
reads the actual plane offset and row stride and copies complete rows into
the model's owned layout, zeroing the padding.

Output frames are `GRAY8` in GStreamer's layout. Rows are padded to four
bytes with zeros. The bridge carries the source sequence, PTS and the
discontinuity flag to the output buffers. `--check` builds both pipelines
without activating them. `--timeout-ms` bounds every frame wait. SIGINT or
SIGTERM cancels within about 20 ms of a frame wait: both pipelines stop,
frames already written stay whole, and the exit status is 130.

The output reports the input caps, stride, plane offset, admitted and
delivered frames, discontinuities and PTS range. Sequence numbers come from
buffer offsets only when a source counts frames (`offset_end = offset + 1`).
Otherwise frames are numbered by arrival, and gaps are detected from
`offset`/`offset_end` continuity.

### Camera (GS-V2, opt-in)

`examples/gs_v2_camera.s7diagram` is a 640×480 YUY2 model at 30 frames/s
with a 320×240 Gray8 crop. The following script opens the named camera,
and CTest never runs it:

```sh
s7gstreamer/tests/gs_v2_camera.py --host <prefix>/bin/s7gst-video \
  --plugin <prefix>/lib/s7/plugins/libs7video-elements.so --device /dev/video0
```

Use `--record-input` with `s7gst-video` to save the input frames that reached
the graph. Supply a new manifest path and run from a private capture directory.
For the saved camera diagram, name the manifest `camera-bound-by-host.json`.
The command publishes the manifest and its sibling `.raw` payload after the
bounded run succeeds. Each frame retains its sequence, presentation timestamp,
and discontinuity flag. The manifest records how many sequences came from
GStreamer source offsets. PTS is in the GStreamer buffer's time domain.

```sh
"$gst_video" --plugin "$video_plugin" --diagram "$camera_diagram" \
  --source file --output crop --frames 24 --input 'v4l2src device=/dev/video0' \
  --sink 'filesink location=live.gray' --record-input camera-bound-by-host.json
"$video_recorder" "$video_plugin" "$camera_diagram" crop 24 replay.gray --gray8
cmp live.gray replay.gray
```

Use absolute paths for the tools, plugin and unchanged saved diagram so both
runs can use the capture directory. The native replay reads the manifest from
that directory and requires only the two capture files.

The camera smoke script reports the following measurements.

- the negotiated caps
- source sequence gaps (lost frames)
- the frame rate measured from PTS against the nominal rate
- output luma statistics
- frame ages from the capture PTS: at S7 admission (`latency_admit`) and at
  handoff of the output frame (`latency_output`), as min, p50, p95 and max.
  They exclude sensor exposure and display, and are reported only for live
  sources.

It also checks that a second concurrent open and a missing device both
fail visibly while the first run completes. `--display` adds a run shown in
a `glimagesink sync=false` window, which accepts GRAY8 without a converter.
`--unplug-test` asks you to unplug the camera during a long run, checks the
visible failure and whole-frame output, waits for the camera to return and
checks that a new run succeeds.

## Limits

- GStreamer cannot be unloaded safely. The provider module is linked
  `-z nodelete`, so unloading it leaves its code mapped.
- Starting and stopping are bounded, in the provider and in `s7gst-video`.
  An element can block both: `filesrc` opening a FIFO waits for a writer, and
  `filesink` for a reader; `filesrc` reading a FIFO whose writer sends nothing
  holds a stop until the writer closes. Pipelines start on a helper thread, so
  a start returns at its deadline (1 s in `s7hw`, `--timeout-ms` in
  `s7gst-video`) or on cancellation. The waiting `filesrc` or `filesink` is
  then woken: the other end of the FIFO is opened without blocking and closed
  at once. A start still blocked after 200 ms, or a stop not done after 500 ms,
  is left on its helper thread, which finishes stopping the pipeline when the
  element returns. `s7gst-video` then exits without waiting for it.
- A program that scans files (for example an endpoint security agent) may open
  a FIFO briefly, which lets a waiting writer proceed and then fail with EPIPE.
  A writer that opens the FIFO read-write (Linux) is not affected.
- A fragment must expose an always pad. A parser with sometimes pads, such as
  `wavparse`, must be followed by another element, such as `capsfilter`.
- GS-A2 ran on the BOMGE (2026-12-13) but is not qualified. At a 256-frame
  cycle and 512-frame reserve, 5 of 10 bypass runs kept continuous audio
  (25.8-31.7 ms in-to-out, constant within a run; native PipeWire: 10 of 10
  at 26.3 ms), and all 3 one-sample-delay runs matched the oracle exactly.
  Lost runs were all warned about. See
  [open problems](../docs/OPEN_PROBLEMS.md#audio-device-path-continuity).
  Windows is not qualified.
  GS-V2 camera smokes passed on Linux. Frame ages exclude exposure and
  display, so they are not photon-to-photon latency. Windows needs GStreamer in the
  MSYS2 sysroot, and its WASAPI and Media Foundation elements are untested.
