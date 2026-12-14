# S7 0.3.0 — mandatory GStreamer audio and video integration

**Accepted release objective: 2026-11-20.** The synthetic GS-A1 and GS-V1
paths have been implemented in the separate [s7gstreamer](../s7gstreamer/README.md)
library and pass on the Ubuntu development host and the Fedora 45 VM
(2026-12-04/05, see [implementation status](#implementation-status-2026-12-04)).
GS-V2 passed on both with the HP camera: capture, frame age, a display sink,
permission denial, unplug and recovery (2026-12-05). GS-A2 live duplex
(`pipewiresrc`/`pipewiresink` on one PipeWire clock) is implemented and its
bypass, one-effect and native-comparison runs were done on the BOMGE
(2026-12-13). GS-A2 is not qualified: GStreamer kept continuous audio in 5 of
10 bypass runs against native PipeWire's 10 of 10, with every loss flagged
([evidence](performance/gs_a2_native_comparison_bomge_2026-12-13.json)). At
that point H6 still needed GS-A2 continuity, the installed GS-X checks and
release-candidate qualification.

On 2026-12-14, Studio ran the saved GS-A1 identity diagram through the
installed provider on Fedora 45. All 480 signed stereo frames matched the
input byte for byte. Opening the diagram with the provider disabled
produced no output. An explicit run then reported how to enable the module.
The SDK's six device-free checks passed. [Studio setup](../s7gstreamer/README.md#audio-saved-diagrams-with-backend-gstreamer)

GS-X passed on the Fedora 45 and Ubuntu 26.04 development packages. The
fresh, minimal and upgrade checks covered the installed media tools, Studio
Run, missing optional dependencies and offline validation. The main build
was also staged without the GStreamer adapters and reported that backend
unavailable on an explicit run. Repeat GS-X on the pinned candidate.
[Install evidence](NATIVE_LINUX_PACKAGES.md#gs-x-development-package-check-2026-12-14)

The buffered BOMGE profile passed four 25-second GS-A2 analog tests, with
bypass and a one-sample Delay under normal and stressed load. The live
provider queues the requested 512 startup frames before sending graph
samples. Bypass held at 41.1667 ms and Delay held at 41.1875 ms. An injected
stall returned an explicit underflow, and SIGINT cancelled the active stream
in strict mode. The final strict-mode bypass ran for 20 seconds per load
at 38.9583 ms with a stable analog return and zero emergency output.
Removing the BOMGE PipeWire profile ended the run with a target-loss error.
GStreamer also printed a caps diagnostic during removal. Restoring Pro
Audio let the same graph run again. Repeat the named profile
on the release candidate. [Bench evidence](performance/bomge_audio_2026-12-14.json)

The maintainer requires GStreamer as an **S7 production integration for
both audio and video**, not merely as a helper in a video test harness.
This is gate **H6** of [0.3.0](RELEASE_0.3.0.md) and the
[qualification work plan](RELEASE_0.3.0_WORKPLAN.md).

Read the [current audio I/O contract](HARDWARE_IO.md),
[low-latency audio execution proposal](../education/mit-audio/REALTIME_PROFILE.md),
[whole-frame video design](VIDEO_IO_FRAME_DESIGN.md) and
[Full HD experimental report](VIDEO_IO_FULL_HD.md).
Native PortAudio/PipeWire and the FFmpeg research path remain useful
independent comparators; they are not replaced by declaring GStreamer a
universal source/sink.

## Backend-neutral hardware-to-model boundary (H8)

GStreamer is a production **media adapter**, not the definition of the
S7 causal algorithm. The adapter owns caps/buffers/timestamps and media
lifecycle; a separate execution host owns pacing, bounded transfer and
physical effects; the same processing model runs against recorded/synthetic
and opt-in live media inputs without changing the DSP algorithm. Preserve
actual frame/sample positions, gaps and source-clock provenance. Offline
replay must not activate devices. H6 GStreamer tests remain mandatory;
the independent H8 audio/video profiles are
[BR-A/BR-V](RELEASE_0.3.0_WORKPLAN.md#h8-bridge-qualification).
Do not import the 0.4.0 native compiler into 0.3.0.

## First supported profile and conceptual data paths

Support a documented **Linux GStreamer 1.x** profile on named tested
hosts with explicit plugin/capability discovery. The precise version,
selected installed plugins and supported caps are recorded in the
release evidence; do not promise every optional GStreamer plugin/codec.

```text
Audio input:
  GStreamer selected source -> appsink -> owned S7 audio boundary
    -> actual S7 causal audio DSP graph
    -> owned S7 audio boundary -> appsrc -> selected output

Video input:
  GStreamer test/camera source -> appsink -> owned S7 frame boundary
    -> actual S7 whole-frame transform -> owned S7 frame boundary
    -> appsrc -> selected output/encoder/viewer
```

Names above are roles, **not invented current element APIs**.
An approved design must specify the concrete plugin, typed S7 boundary,
stream ownership, graph lifecycle, rate-domain interaction and package
surface. GStreamer must deliver samples/frames *through* an S7 graph,
not bypass it in an external `gst-launch` pipeline. Headless operation
is essential; Studio integration additionally observes and configures
the same processing graph without running its DSP in a UI thread.

**Audio minimum:** mono/stereo raw PCM at 48 kHz, with a named
F32 or I16 profile and explicit interleaving, channel order, full-scale
meaning, negotiated caps and output sample mapping. Exercise a bypass
graph and at least one verified S7 effect (e.g. gain/EQ/delay), using
synthetic data first and an opt-in actual mic or guitar interface.
Measure GStreamer-path physical analog loopback latency and software
processing/buffer metrics **separately** from the native PortAudio/
PipeWire baseline. The goal of low-latency effects applies to S7;
GStreamer may have a distinct measured performance envelope. Never
hide a clock mismatch through unreported implicit resampling.

**Video minimum:** bounded whole frames through one precisely named
raw RGB or YUV geometry/format profile (e.g. 640x480, nominal 30 fps).
Exercise a deterministic S7 grayscale/ROI transformation, source
capture or generated frames, and output/viewer. Define stride, planes,
colorspace, sequence, timestamp and any explicit conversion. An
encoded path (such as JPEG/H.264) is optional for the first correctness
profile, but when supported its codec/caps, keyframes and lossy
tolerances must be explicit.

**Multi-device or distributed A/V synchronization, general-purpose
adaptive resampling, arbitrary codec coverage, end-to-end zero-copy
and production Full HD remote streaming are NOT implied by this minimum
adapter profile.** They require separate documented capability claims
and tests if implemented.

## Architecture, safety and timing invariants

1. **Explicit opt-in and capability checks.** Constructing, parsing,
   validating or opening a diagram does not activate microphones,
   speakers or cameras. Missing plugins/caps/devices fail visibly.
   No unexpected decoder or fallback pipeline may replace a requested
   exact format or security profile.
2. **Owned memory and stable lifetime.** GStreamer `GstBuffer`
   and mapped-memory lifetime, plane strides and offsets, reference
   counts and S7-owned copies/leases are explicitly modeled. Do not
   retain an `appsink` buffer pointer after release. Never treat an
   encoded packet as a decoded frame.
3. **Time semantics.** Keep GStreamer pipeline running time, PTS/DTS,
   buffer duration, nominal sample/frame rate, hardware timestamp,
   host callback time and S7 graph step/index distinct. Report caps
   renegotiation and discontinuity. No software wall-clock timestamp
   is relabeled as ADC acquisition time or UTC.
4. **Bounded flow control.** Specify allocation limits, queue depth,
   maximum worker wait, blocking or explicitly selected drop policy,
   end-of-stream/drain and cancellation. Report underrun, overflow,
   dropped/duplicated media, conversion, late frames and the valid
   output prefix. A media buffer is not a model-step delay.
5. **Causal runtime.** Do not run arbitrary graph evaluation,
   allocation, logging, UI rendering or blocking locks inside
   real-time audio callbacks. Use a bounded owned processing worker.
   Preserve normal graph state transitions, observer separation,
   error visibility and sample-to-output mapping.
6. **Safety.** Initialize audio gain conservatively and monitor via
   headphones for microphone/guitar tests; avoid microphone-speaker
   feedback. No actual hardware is opened during CI.

## First native adapter design for review

| Boundary | Owner and first supported profile |
| --- | --- |
| GS-A1 | **Maintainer decision, 2026-12-04:** GStreamer lives in a separate plugin library, `s7gstreamer`. Its external provider module (ABI v2, backend `gstreamer`) implements the existing `hardware::Provider`, `DuplexProvider` and `FinitePlayback` contracts. The execution host owns the two app endpoints and supplies the explicitly selected finite source and destination. Saved `AudioSource` and `AudioSink` elements share one session. Mono or stereo S16LE is interleaved at 48 kHz, with each signed code copied once per channel. |
| GS-V1 | A separate whole-frame host feeds one packed U8 buffer into the saved VID01 processing model per frame. The input bridge reads the actual plane offset and row stride. It copies complete rows into owned storage and checks the crop geometry against caps. Output uses the resulting compact Gray8 image, with any destination row padding filled explicitly. |
| Packaging | `s7gstreamer` is built against an installed S7 SDK, like `s7video`. The main build never links GStreamer, so the disabled configuration is the default build. The provider installs to `lib/s7/providers`. The video host `s7gst-video` uses the header-only `s7video` frame-binding interface and loads the `s7video` element plugin at run time. |

For finite audio replay the source sample index defines the software clock
for the duplex session. The owner pulls with a deadline, validates caps
and frame alignment, and retains at most one partially consumed input
buffer. `hardware::Run` executes the saved graph on its stepping thread.
The writer stamps output from the accepted sample position and bounds
both queued buffers and their payload bytes. A deadline or cancellation
interrupts a stalled transfer. Only downstream EOS after the valid tail
counts as a completed drain. The host records received, committed,
accepted and delivered frames separately. Physical GS-A2 additionally
requires evidence that both device endpoints use the same sample clock.

The first video profile accepts one packed RGB24 or limited-range BT.601
YUY2 plane at 25 frames/s. A buffer may include row padding. Its mapped
extent must contain the complete specified image, and caps changes, invalid
stride, unexpected colour range or truncated payload must produce a
visible error. The host keeps PTS and its segment timebase separate from
graph step and capture provenance. Emitters and callbacks only move bounded
buffers. Both hosts release maps before the backing buffer is released.

### Device-free boundary measurements

On Fedora 45 with GStreamer 1.28.9, the following probe exercised appsrc,
appsink and bus EOS. It uses the same PCM and padded frame fixtures as
AU02 and VID01. It requires Python GObject introspection for Gst, GstApp
and GstVideo.

```sh
python3 tools/check_gstreamer_fixtures.py
```

In mono and stereo the probe preserved all 17 signed PCM frames in
chunks of 7, 7 and 3, including PTS, duration and offsets. Both 5 × 3
video buffers preserved their 16-byte stride, single-plane layout,
48-byte payload and frame timing. All four pipelines delivered EOS
after the last sample. These measurements cover the application endpoints.
GS-A1 and GS-V1 additionally require an intervening S7 graph, negative
cases and adapter lifecycle checks. [GStreamer appsrc](https://gstreamer.freedesktop.org/documentation/app/appsrc.html)
and [appsink](https://gstreamer.freedesktop.org/documentation/app/appsink.html).

## Implementation status (2026-12-04)

The commands and fragment rules are in [s7gstreamer/README.md](../s7gstreamer/README.md).
In summary:

- The provider prepares pipelines without changing their state.
- Fragments may name only permitted element factories. Converters need
  explicit permission and are then reported.
- A capsfilter fixes the exact application format, so a mismatch fails
  negotiation instead of being converted.
- Duplex sessions admit a live capture source only in the GS-A2 profile:
  one `pipewiresrc` and one `pipewiresink` on the two nodes of one PipeWire
  device that report one `clock.name`, checked in the registry before any
  stream connects. Continuity is warned about by default, or stops the run
  with `"xrun":"fault"` ([s7gstreamer README](../s7gstreamer/README.md)).

The video bridge accepts GstVideoMeta and copies rows using the actual
offset and stride.

Evidence was gathered on the Ubuntu 26.04 development host with GStreamer
1.28.2, GCC 16 trunk and Clang. `ctest -R s7gstreamer_sdk_smoke` runs
`tools/test_gstreamer_sdk.sh`, which builds `s7video` and `s7gstreamer`
against the installed SDK and runs five tests:

| Test | Result |
| --- | --- |
| `s7gst_gs_a1` | `s7hw --run` on the saved [identity, F32 gain and delay diagrams](../s7gstreamer/examples). 17 AU02 stereo frames came through exact for graph blocks of 1, 7 and 16 and source buffers of 1, 7 and 31 frames, in mono and in stereo. Gain matched x·0.5 exactly. The one-sample delay state was preserved across blocks. |
| `s7gst_gs_a1` negative cases | Rate and format mismatches failed negotiation with `unsupported`. The run also refused a reversed channel order, a converter without permission, a missing element, a missing input file and a live duplex source. Input shorter than the run reported `disconnected` with 17 committed frames. A FIFO source stalled after 7 frames reported `timeout`, and SIGINT reported `cancelled`. A FIFO source without a writer reported `timeout` at the 1 s start deadline, and SIGINT 0.5 s into the start reported `cancelled` (2026-12-07). `s7hw --check` passed with the input absent. |
| `s7gst_audio_provider` | Covers module load, reload and backend selection, and discovery of permitted factories only. It checks that prepare activates nothing: a missing file is reported only at start. It also checks partial reads with sample-accurate PTS and finite playback that drains on downstream EOS. Draining before the frame limit is an underflow. Stalled reads time out within their deadline and cancel promptly. A start blocked on a FIFO without a writer returns `timeout` at a 300 ms deadline, and `cancelled` on `cancel()` or the stop token; afterwards no reader holds the FIFO (2026-12-07). |
| `s7gst_call` | The helper behind interruptible start: a woken call times out or is cancelled without being abandoned; a call that ignores every wake is abandoned after the grace period, and its cleanup runs on its own thread once it returns. |
| `s7gst_gs_v1` | `s7gst-video` on the saved [BR-V diagram](../s7video/examples/br_v.s7diagram), the same model the file replay uses. Gray8 output, including GStreamer's zeroed row padding, matched an independent calculation for input strides 16, 17 (odd) and 24. A derived limited-range YUY2 model with padded rows was also exact. Rejected cases: full-range YUY2, wrong geometry or format, converters, choosers, missing elements and input, truncated or short input. A stall reports the bounded wait after two frames; with the writer still open the host exits in about 1 s. An input FIFO without a writer and an output FIFO without a reader end with a start error at `--timeout-ms`, and SIGINT during that start exits 130. `--check` activates nothing. |
| `s7gst_video_bridge` | appsrc-driven checks: plane offset 4 and stride 20 read from GstVideoMeta, sequence taken from frame offsets, offset gaps and DISCONT flags reported. It also checks truncated planes, renegotiation, stalls, early EOS, colour range and the PTS, sequence and discontinuity carried on GRAY8 output. Bounded lifecycle: reader and writer starts on FIFOs without a peer time out at 300 ms or cancel, and a stop held by a silent writer returns within its grace and finishes after the writer closes (2026-12-07). |

The C++ tests and the video host also passed under AddressSanitizer and
UndefinedBehaviorSanitizer with leak detection, which found and fixed a
pipeline reference leak. GS-A1 under a sanitizer needs a sanitized SDK
(`S7_SANITIZE`) and was not run. ThreadSanitizer was not run.

**GS-V2 camera smoke (2026-12-04, maintainer-authorized).**
[`gs_v2_camera.py`](../s7gstreamer/tests/gs_v2_camera.py) ran `v4l2src
device=/dev/video0`, an HP 5MP Camera (UVC), through the saved
[640×480 YUY2 model](../s7gstreamer/examples/gs_v2_camera.s7diagram). The
camera negotiated `YUY2 640x480 30/1 colorimetry=2:4:16:1` exactly, with no
converter. Results from two runs, which agreed:

- All 150 frames were admitted, committed and delivered as 320×240 GRAY8.
- The source sequence ran 0–150: one lost frame and one reported
  discontinuity.
- PTS span 9.148 s, so 16.29 frames/s measured against 30 nominal.
- Host CPU was 4%.

Since only one sequence number is missing, the camera itself delivered
about 16 frames/s in that lighting. S7 backpressure would have shown as
large gaps.

A second concurrent open failed visibly with `S_FMT ... Device or resource
busy` while the first run completed. A missing device failed visibly.

**Fedora 45 VM (2026-12-05, maintainer-authorized).** On the Fedora 45 VM
(GStreamer 1.28.9, GCC 16.2.1, Release), `ctest -R s7gstreamer_sdk_smoke`
passed all four tests at commit 954598d. The same HP camera was then passed
through to the VM with VirtualBox USB passthrough (EHCI, USB 2.0):

- Permission denial: before access was granted, the device ACL admitted only
  the graphical-login account. `s7gst-video` failed with exit 1, no frames
  admitted and `Could not open device '/dev/video0' for reading and writing
  ... Permission denied`. Access was then granted for the test with a
  temporary `setfacl -m u:<user>:rw /dev/video*`.
- `gs_v2_camera.py` passed twice. Caps were again exactly `YUY2 640x480 30/1
  colorimetry=2:4:16:1`, and 150 of 150 frames were delivered. The source
  sequence ran 0–152 and 0–151, i.e. 3 and 2 lost frames. Measured rates
  were 17.47 and 16.40 frames/s against 30 nominal. A concurrent open
  failed with `Device or resource busy`, and a missing device failed
  visibly.
- Unplug: a 600-frame run was started and, about 5 s in, the camera was
  detached from the VM (`VBoxManage controlvm <vm> usbdetach <uuid>`).
  `s7gst-video` failed with exit 1 after 75 admitted frames, with `Could
  not read from resource ... poll error 1: Invalid argument`. The process
  ended about 0.25 s after the detach. The output held exactly 75 whole
  320×240 frames (5,760,000 bytes) and no partial frame.

The permission case was run by hand because it needs a device ACL change.
The first unplug was also run by hand; `gs_v2_camera.py --unplug-test` now
automates it (below).

**Frame age, display and recovery (2026-12-05, maintainer-authorized).**
For a live source, `s7gst-video` reports frame ages from the capture PTS,
which v4l2src takes from the driver's capture timestamp in pipeline running
time:

- `latency_admit` is the age when S7 takes the frame.
- `latency_output` is the age when the S7 output frame has been handed to
  the output pipeline.

Neither includes sensor exposure or display presentation, so they are not
photon-to-photon latency. `gs_v1.py` checks the fields with a live
`videotestsrc`: ages are non-negative, output follows admission, frames are
paced at 25/s, and a file source reports `latency=not-measured`.

| Run | Measured | Age at S7 admission, p50 / p95 / max | Age at output handoff, p50 / p95 / max |
| --- | --- | --- | --- |
| Ubuntu host, file sink | 28.28 frames/s, 1 lost of 151 | 32.63 / 59.81 / 145.71 ms | 34.23 / 60.98 / 147.50 ms |
| Ubuntu host, `glimagesink sync=false` | 150 frames shown, 1 lost | 32.45 / 36.91 ms | 34.16 / 38.67 / 151.51 ms |
| Fedora 45 VM, file sink | 29.19 frames/s, 1 lost of 151 | 32.43 / 44.13 / 142.21 ms | 34.18 / 45.87 / 143.80 ms |

The source reports a 33.3 ms latency, one frame period: a buffer leaves the
driver about one frame after its timestamp. S7 admission, the saved model
and output handoff add about 1.7 ms at the median. The maximum is the first
frames after start. The display window was not inspected; the run with
`glimagesink` completed with all frames delivered.

`glimagesink` accepts GRAY8 directly, so no converter is inserted. It is
itself a bin; the fragment check now treats a permitted element that is a
bin as one endpoint. An anonymous `( … )` bin and unlisted elements are
still refused (`gs_v1.py`).

`s7gst-video` now handles SIGINT and SIGTERM. A frame wait checks for a
request at least every 20 ms; both pipelines then stop, whole frames
already written stay, and the exit status is 130 with `status=cancelled`.
`gs_v1.py` cancels a live `videotestsrc` run after about 15 frames: three
runs stopped in 9–13 ms. Since 2026-12-07 a pipeline whose stop does not
finish within 0.5 s, such as a `filesrc` reading a FIFO whose writer sends
nothing, is left on a helper thread and the host exits without it (ADR-032). Under AddressSanitizer, linking `glimagesink`
reports leaked caps features inside GStreamer's GL library
(`gst_gl_upload_transform_caps`). `tests/lsan.supp` suppresses only that
function for the GS-V1 test.

`gs_v2_camera.py --unplug-test` on the Fedora VM: about 4 s into a
3000-frame run, the camera was detached from the VM and reattached 5 s
later. The run failed after 5.1 s with 120 frames admitted, exactly 120
whole frames written and `poll error 1: Invalid argument`. The first new
30-frame run after `/dev/video0` returned succeeded 1.8 s later, including
the run itself. The device ACL was restored before that run.

Still open for H6:

- GS-A2 continuity: playback gaps at normal load and capture cycles lost
  under CPU load, neither seen with native PipeWire duplex on the same
  interface ([open problems](OPEN_PROBLEMS.md#audio-device-path-continuity)).
- GS-X installed and native package checks, a Studio route and missing
  optional plugin cases beyond the element checks. Cancellation during start
  and stop is done for the audio provider and `s7gst-video` (ADR-032,
  2026-12-07).
- Repeating every gate on the pinned release candidate.

## Mandatory acceptance tests

| Case | Workload and reference | Expected observable failure or boundary test |
| --- | --- | --- |
| **GS-A1** | Offline `audiotestsrc` or `appsrc` known PCM -> actual saved S7 identity/gain graph -> `appsink`; compare exact indexed PCM samples with independent oracle | Unsupported caps/rate, wrong channel order, short buffer, EOS/drain and tail handling |
| **GS-A2** | Live same-clock opt-in audio I/O via GStreamer -> S7 bypass/one effect -> output; physical loopback latency distribution, xrun/CPU/queues vs native baseline | Worker stall, underrun, disconnect and clean cancellation; accurately report any device/server conversion |
| **GS-V1** | `videotestsrc` or `appsrc` known frames -> actual S7 grayscale/ROI transform -> `appsink`; independent pixel/stride/sequence reference | Odd stride, invalid format/caps, source stall and truncated plane |
| **GS-V2** | Opt-in real camera -> S7 frame transform -> output/viewer through selected GStreamer source/sink | Permission denial, camera unplug, EOS and explicit drop/frame-rate statistics |
| **GS-X** | Lifecycle and packaging: plugin load/unload, missing optional plugin, cancellation during start/stop, installed package and disabled-backend build | Never activate a real device in normal CI; no hidden codec fallback or resource leak |

Test code should include deterministic synthetic/fake media flows and
additional opt-in hardware tests. Record the *actual saved S7 graph*
SHA, GStreamer version and caps, backend/device/driver, samples/frames
admitted and delivered, sample rate and PTS provenance, queue allocation,
CPU and latency distribution. A visually correct video or audible audio
alone is not enough.

## Delivery sequence

1. Design review of GStreamer adapter interface alongside S7 audio
   duplex and video whole-frame ownership contracts; decide one
   common bounded media-session abstraction **only if measured
   semantics actually match**, not by forcing audio and video into
   a single clock model.
2. Land synthetic **GS-A1** and **GS-V1** with production adapters,
   independent oracles and lifecycle faults.
3. Land **GS-A2** and **GS-V2** on named opt-in hardware with clear
   latency, discontinuity and error evidence.
4. Run **GS-X**, package and Studio checks and compare final results
   against the independent native audio and FFmpeg paths.
5. Close H6 only when both audio and video pass. The video `VID04`
   smoke case may reuse GS-V1 evidence but **must not replace
   GS-A1/GS-A2**.

The S7 0.3.0 release is blocked if either mandatory audio or video
GStreamer path lacks the above acceptance evidence. Any change to
causal execution, port data ownership or media clock semantics
requires a reviewed architecture decision and regression tests.
