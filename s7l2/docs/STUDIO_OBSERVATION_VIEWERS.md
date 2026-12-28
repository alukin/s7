# Studio Observation Viewers

Studio shows observed signals in viewer windows: **Scope** (signals over model time), **Phase Portrait** (one signal against another) and **3D Phase Trajectory** (three signals as a continuous curve in space). The 2D viewers draw with **Qt Graphs**; the 3D viewer draws with **Qt Quick 3D**. Both are embedded in the Qt Widgets application through `QQuickWidget`. This page describes the design, how to add a viewer type, how it is tested, and what remains to be checked by eye.

Observation stays outside computation (ADR-011, ADR-012, ADR-013 in `../../doc/S7_Architectural_Decisions.md`): viewers read samples and never step, pause or alter the runtime. Nothing here touches `s7core`, `s7runtime` or `s7observe`, which remain free of Qt.

The [Observers dock](STUDIO_OBSERVERS_DOCK.md) hosts independent compact
presentations for supported observer types. `LinePlotView` and the
`TrajectoryPlotView` are shared plot components, used by full windows and
previews without reparenting full windows. `ViewerType::createPresentation`
registers a preview factory. Bounded `preparePreview`/`PreviewWorker` data
preparation is separate from these widgets. `ViewerManager` owns live trigger
settings and applies them before production; preview creation is read-only.
Analytic display preparation also uses the shared two-thread analysis pool:
workers project time-frequency maps, retain input envelopes, prepare frequency
slices and response curves, and generate surface meshes, contours and heatmap
images. Workers receive immutable data/settings snapshots and return plain
buffers; Qt widgets, series and Quick 3D geometry are updated on the GUI thread.
Display workers keep at most one executing request and one replaceable pending
request. Live Oscilloscope polling waits for the current preparation to finish
and skips redraws while the capture is unchanged. New settings invalidate
obsolete results. Hiding or clearing cancels outstanding preparation, and
the last valid plot remains visible until a replacement is ready. Transform, preview and display workers
yield after each job. Each worker queues its next request behind jobs already
waiting in the pool, so a busy viewer cannot occupy a thread indefinitely. Response and slice curve reduction
preserves endpoints and both coordinate extrema in source order, with at most
4,096 drawing points per continuous curve; full results remain available for
numeric inspection and export.
`ObservationSource` keeps up to 4,096 recent records per channel and a separate
model-time overview for Scope. The overview retains endpoints and extrema
across the configured run duration or the latest 20 model seconds of a
continuous run. These caches can supply a preview without replaying the journal.
Analysis previews are computed by the same headless spectral processors as the
full windows. Time–frequency previews show an STFT magnitude map; response
previews show measured impulse gain. For a completed recording of at most
65,536 total records, a bounded paginated worker scan preserves the entire
interval, including early transients. Larger/running time–frequency captures
use recent tails. Completed preview results are reused until their source or
settings change, including across dock hide/show; graphics surfaces are released
while hidden. They do not reread the journal on each refresh.
Heatmap image reduction uses area filtering so narrow impulse columns remain
visible at dock sizes.
These are labeled default previews: STFT uses a periodic Hann window of up to
256 samples and a 50% hop; the gain preview uses a dB reference of one. Full
windows retain their independent transform and display controls.

The separate [live oscilloscope](LIVE_OSCILLOSCOPE_PROTOTYPE.md) uses a
bounded acquisition source and does not journal live-only channels. The data-flow
and full-run journal descriptions below apply to the existing recording viewers.
Its **Time**, [**Spectrum**](STUDIO_SPECTRUM.md), and
[**Constellation / XY** and **Correlation**](STUDIO_PAIR_ANALYSIS.md) tabs share
coherent raw frames. Only the visible tab of a visible, non-minimized window
submits analysis; inactive tabs stop polling and cancel pending work. Acquisition
continues independently. Returning restarts FFT averaging/hold and XY persistence
from retained data. Analysis uses a shared two-thread pool, separate from causal
execution. Use the recording Scope's Save Run/CSV workflow when full-run results
are required. [Live window inspection/export](STUDIO_WINDOW_INSPECTION.md) pins
immutable raw/derived data for A/B cursors, inclusive statistics and asynchronous,
atomic JSON/CSV export. Window files do not claim full-run capture or support
recording-Scope import.

[Edge triggering](STUDIO_TRIGGERING.md) runs in `LiveAcquisition::append()` on
the producer. Fixed double capture banks preserve one completed frame while the
next is collected; a trigger-relative Time axis leaves absolute raw timestamps
unchanged. Analysis workers, rendering and trigger capture remain separate.

## Data flow

```text
LocalSchemaRunner stepping thread
  NodeRuntime::step() → ObservationService reads selected outputs
       ↓ preallocated sample blocks
  LocalSchemaRunner distributor → LiveAcquisition → Live Oscilloscope and Live Spectrum
       ↓ batched append to the run journal
  ObservationSource → result services → atomic save / CSV export
       ↓ const handle and paged reads on the viewer timer
  ObservationViewer → display projection → Qt Graphs / Qt Quick 3D

  Distributor → coalesced recordingAdvanced signal → MainWindow → ViewerManager::present()
```

A source belongs to one run and outlives individual windows. Simulated runs
hand over a block at 1,024 frames or when a completed step reaches the 20 ms
wall-clock deadline. The notification binds new sources and channels. Existing
viewers read bounded pages on a 16 ms timer. Scope redraws on its own timer when
the visible plot has changed. Source I/O is serialized, and views receive const
handles plus explicit role/channel bindings. A storage error fails the run and
retains an incomplete prefix.

Waterfall and Video Player subscribe to committed array outputs. Waterfall
accepts rank-one F32 spectrum vectors with spectrum metadata. Video Player
accepts compact U8 grayscale `[H,W]` and RGB `[H,W,3]` frames with pixel
format metadata. Studio checks the descriptor when wiring the diagram and
checks the metadata on delivery. The run uses the bindings from its starting
diagram. Rewiring takes effect on the next run.

Each subscription keeps one pending value. Viewers of the same output share
its retained buffer. If the backing pool changes, the stepping thread obtains
admission from the new pool. The status line shows the domain step, source
sequence when present, unread replacements and admission skips. **Pause display**
freezes the window while the model runs and the mailbox keeps the newest
admitted value. Closing a window leaves the mailbox available for reopening
at the latest value. Reset and rerun close the old mailboxes.

Waterfall displays Hz when the spectrum supplies a physical sample rate and
signed DFT bins otherwise. **Time span (s)** sets the vertical scale in model
seconds and defaults to 20 seconds. Waterfall places each retained row at its
committed model time. Gray shows intervals without retained rows and blue stripes
mark known gaps. Adjust the dB limits, power reference and palette to recolor the
retained data. The plot combines adjacent bins by peak power when the raster
would exceed 1024 columns.

Video Player fits each frame to the window and preserves its aspect ratio.
The image owns a copy with Qt-aligned rows, so a paused frame can remain visible
while the producer advances. Its status shows the frame dimensions and Gray8
or RGB8 format. The saved test diagrams exercise the renderer and frame
adapter. Array work plan

Click the printer button in Waterfall or Video Player to preview the print
(then print or close), or use its arrow for **Save as PDF…** without a
preview. The viewer captures its displayed snapshot before opening the
dialog. You can use **Pause display** to select a particular frame before
printing. Printing leaves the model running and retains a single owned
viewer snapshot across both viewer types.

The Waterfall PDF includes its axes, power scale and a row-by-row record
of steps, source identities and gaps. The Video Player PDF preserves the
frame's aspect ratio and includes pixel format, geometry, source row stride
and presentation time when the source supplies one.

## Components (`s7studio/src/viewers/`)

| Component | Role |
|---|---|
| `ObservationViewer` (`observation_viewer.hpp`) | Presentation contract: `widget()`, const-source attachment, explicit `InputBinding` roles/channels, bounded `refreshSource()`, presentation clear and protected sample consumption. It cannot append capture data. |
| `ViewerType`, `ViewerInstanceSpec` | A registered kind of viewer: `typeId` (equal to the diagram observer element type), picker text, the probe suffixes of its fixed inputs (`x`, `y`, ...; empty for Scope's variable channels) and a factory. |
| `ViewerRegistry` (`viewer_registry.*`) | Process-wide list of viewer types; built-ins register in `registerBuiltinViewers()`. The element picker's **Observers** category and `MainWindow` both read it. |
| `ViewerManager` (`viewer_manager.*`) | Owns one Studio window's viewer instances keyed by (type, instance id), so a diagram can hold several viewers of one type. Creates windows only on ensure/open, binds read-only sources, refreshes bounded pages and reports preview loss; destroys windows on diagram switch/shutdown. A viewer window destroyed elsewhere is forgotten immediately. |
| `StepAligner<N>` (`../observation/step_aligner.hpp`) | Joins N coordinate streams into points of one runtime step. Coordinates may arrive in any order; a step left incomplete after eight newer steps started is discarded and counted as dropped. |
| `LinePlotView` (`line_plot_view.*`, `qml/LinePlot.qml`) | 2D plot with line/scatter series and a bounded density image in a `QQuickWidget`. QML forwards cursor-anchored wheel zoom, pan, and the Scope's drag selection to `LinePlotBridge`. Each viewer controls which axes the gestures affect. |
| `TrajectoryGeometry`, `TrajectoryFrameGeometry` (`trajectory_geometry.*`, `qml/Trajectory3D.qml`) | Custom `QQuick3DGeometry`: the trajectory as one line strip, the frame as a wireframe cube with ticks. `OrbitCameraController` rotates (drag) and zooms (wheel). |
| `quick_support.*` | Creating a viewer's `QQuickWidget`, loading its scene with required properties, and tearing it down safely. |

The viewer windows themselves stay in `s7studio/src`: `scope_view_window.*` (with `scope_recording.*`), `phase_portrait_view_window.*`, `phase_trajectory_3d_view_window.*`. The windows/renderers are in `s7studio_viewers`. QtCore-only `s7studio_observation` owns raw sources and shared step alignment; QtCore-only `s7studio_results` implements Scope result projections and serialization. These are independently testable without a GUI application.

### Scope

`ScopeRecording` holds a disposable display/import projection: per channel a bounded preview of 20,000 points thinned uniformly as the run grows, plus a temporary spill file with every sample once the preview is full. Zooming into a spilled region reads full resolution back from the file. Save Run (`.s7scope`), Open Run (comparison overlays), CSV export and the completeness warnings are unchanged; see [SCOPE_RESULTS.md](SCOPE_RESULTS.md). Imports stage into a separate `ScopeRecording`, so no window is created for a failed or successful import.

`ScopeViewWindow` maps each recording series to a `QLineSeries`. **Fit full run**
shows the configured model duration for a finite run and the recorded extent
for a continuous run. With fit disabled, a manually chosen interval carries
across runs. **Auto Y** fits the values within that visible time window. The
ordinary `LinePlot` axes use steps of 1, 2, 2.5 or 5 times a power of ten, with
about one label per 80 pixels horizontally and 50 pixels vertically. The Scope
projection rebuilds its plot when shown. Save and export scan the source at
full resolution.

### Phase Portrait

X/Y pairs of the same step go through `StepAligner<2>`. The display retains up to two million pairs; export reads all available same-step pairs from the source, independently of that cap; at most 200,000 are drawn, as a uniform subsample that keeps the first and newest points when the trajectory is longer (the status line says so). Qt Graphs `LineSeries` join points in insertion order, so a parametric trajectory is drawn as such.

### 3D Phase Trajectory

Triples of the same step go through `StepAligner<3>`. The trajectory is drawn as one continuous line strip (at most 500,000 vertices, thinned like the Phase Portrait). Each data axis is scaled independently into the cube, with tick values at 10 %, 50 % and 90 % of each range and axis titles; data X points right, data Y into the screen, data Z up. Buttons **XY**, **XZ**, **YZ** turn the view to the orthogonal projections the previous viewer showed side by side; **3D** returns to the default view. A red marker shows the newest point. A Qt Graphs 3D scatter was not used: unconnected points do not show a trajectory.

### Live spectrum

`LiveSpectrum` (`live_spectrum_window.*`, computation in
`analysis/live_spectrum.*`) is a simple live spectrum analyzer. It reads the
newest samples of its live source (no recording), runs a Hann-windowed FFT in
place every 50 ms and shows amplitude in dBFS (a unit-amplitude sine reads
0 dBFS). A gap or nonfinite value in the selected interval clears the spectrum
and its peak history. Analysis resumes once the latest FFT window contains
consecutive, finite samples. One channel is a real signal: one-sided, log (default) or linear
frequency. Two channels are I and Q: two-sided around 0 Hz, linear, for an SDR
through `ComplexToReIm`. Radio buttons choose **Bars** (LED columns in green,
yellow and red with falling peak caps, default 32 bars, the strongest bin per
band) or **Curve** (a filled trace with a decaying peak), and **Log** or
**Linear** frequency. Observer parameters `bars`, `style`, `frequency_scale`,
`fft_size`, `floor_db`, `input` and `centre_hz` set the initial view. See
`examples/audio/microphone_spectrum.s7diagram` and
`examples/sdr/live_spectrum.s7diagram`.

## Qt integration

- **QQuickWidget per viewer.** Each viewer owns its widget and QML engine, so instances share no QML state. The scene is created on first show, unparented and stored before it is added to the layout: constructing a `QQuickWidget` as a child of a visible widget processes events and would re-enter `showEvent`.
- **C++ owns the state.** QML receives one bridge object as a required property (`plot`, `trajectoryView`). Series and geometries are C++ objects; tests check them without rendering.
- **Teardown.** `unloadQuickScene()` clears the source (destroying the QML objects synchronously) before deleting the widget, then the bridge and data objects go. Removed `QLineSeries` are emptied and kept until the plot is destroyed, because `GraphsView` releases removed series on its next polish.
- **Rendering backend.** Qt Quick picks the platform's RHI backend (OpenGL, Vulkan, Direct3D 11/12, Metal). Under `QT_QPA_PLATFORM=offscreen` Qt Graphs still renders (software), while Qt Quick 3D prints *"Qt Quick 3D is not functional"* and draws nothing; viewer data, geometry and QML loading still work, which is what the automated tests check.
- **High DPI and resizing.** `SizeRootObjectToView`; QML sizes in device-independent pixels.
- **Resources.** The QML files are compiled into the library as Qt resources (`qrc:/s7studio/viewers/`) with `qt_add_resources`; no QML module or `qmlcachegen` step, so the Windows cross build needs only the host `rcc`.

## Build requirements

- Qt ≥ 6.9 with Qml, Quick, QuickWidgets, Graphs and Quick3D (`find_package` in `s7studio/CMakeLists.txt`). 6.9 is the first release with `GraphsView.plotArea`, used to anchor zooming at the cursor. Use the repository's dependency scripts for platform packages.
- Studio analysis also requires double-precision FFTW 3 (`fftw-devel` on Fedora,
  `libfftw3-dev` on Ubuntu, or the Windows sysroot's FFTW package). This private
  analysis library is separate from the out-of-tree `s7spectral` runtime plugin;
  headless builds do not acquire an FFTW dependency through Studio.
- At run time the QML modules `QtQuick`, `QtQml`, `QtGraphs`, `QtQuick3D` and `QtQuick3D.Helpers` must be importable: Ubuntu and Fedora packages are in `tools/install_deps_ubuntu.sh` and `tools/install_deps_fedora.sh`; `tools/windows/package.sh` copies them into `qml/`; `tools/linux/package.sh` passes the scenes to linuxdeploy-plugin-qt.
- `-DS7_BUILD_STUDIO=OFF` builds no Qt at all, as before.
- Licensing: Qt Graphs and Qt Quick 3D are available under GPLv3 or a commercial license (not LGPL). Studio is GPL-3.0-or-later, so this is compatible; the LGPL runtime libraries do not use Qt.

## Adding a viewer type

1. Write a window class deriving from `QWidget` and `viewers::ObservationViewer`. Keep its presentation caches private; consume the roles supplied in each sample, not probe-name conventions. Do not write recording data from the window. Align steps with `observation::StepAligner<N>` if it combines several probes, draw with `LinePlotView` or a QML scene of its own (`createQuickWidget()` + `loadQuickScene()`, passing a bridge object as a required property, and `unloadQuickScene()` in the destructor).
2. Give it a `static auto viewerType() -> viewers::ViewerType` with a unique `typeId`, picker text, `inputSuffixes` and a factory that validates the `ViewerInstanceSpec` (return `nullptr` to reject it). The window is created hidden and unparented; `ViewerManager` owns it.
3. Register it: add `registry.add(MyViewer::viewerType())` to `registerBuiltinViewers()` (or call `ViewerRegistry::instance().add()` from a plugin hook). The element picker, `MainWindow` routing and lifecycle need no change.
4. Diagram side: an observer element type must exist with that `typeId` and its input ports (`diagram/element_ports.cpp`: `isObserverElementType`, `isAxisObserverElementType`, `elementPorts`). That is the diagram's representation of observation, outside the functional graph, and deliberately separate from the viewer.
5. Add the sources to `s7studio_viewers` (and QML files to its `qt_add_resources`), and add tests: data/alignment checks against same-step headless values, closing/reopening, clearing, and QML loading (`quickWidget()->status() == QQuickWidget::Ready`).

## Tests

| Test | Covers |
|---|---|
| `s7studio_viewers` | Registry (built-ins, adding/replacing a type routed by the unchanged manager), several instances per type, routing and X/Y/Z step alignment with interleaved observers, capture-loss propagation, clear, close/reopen, viewers destroyed elsewhere, `closeAll` (diagram switch), shutdown with viewers open, plot range/zoom/pan/fit/legend/overlay state, LinePlot.qml and Trajectory3D.qml loading, trajectory geometry mapping and thinning, independent 3D instances. |
| `s7studio_scope_view` | Scope preview resolution and bounds at 1/10/100 kHz, Fit full run, Auto Y within the visible window, zoom/pan anchoring, CSV precision and escaping. |
| `s7studio_window_lifecycle`, `s7studio_observer_presentations` | Model-time ranges at 1 and 10 kHz, including manual scales and the recorded Scope preview. |
| `s7studio_time_frequency`, `s7studio_waterfall_history` | Stable model-time ranges at 1 and 10 kHz with bounded transform samples and spectrum rows. |
| `s7studio_live_oscilloscope`, `s7studio_observation_capture` | Redraws when rolling acquisition advances and delivers partial blocks during a slow simulation. |
| `s7studio_scope_lifecycle` | Spill-backed save/open, overlays, malformed-input rollback, zoomed disk-backed history; the real worker through pause/resume/stop/reset/rerun, also routed through `ViewerManager` into a Phase Portrait that must equal the same-step pairs; mailbox overload; storage failure. |
| `s7studio_scope_run`, `s7studio_phase_portrait`, `s7studio_phase_trajectory_3d` | MainWindow end to end with example diagrams: every recorded point equals the same-step headless state and the discrete analytical solution (`1e-10`), drawn data within axis ranges, labels, opening before/after the run, closing/reopening, clearing, out-of-order coordinates. |
| `s7studio_nonlinear_pendulum` | Scope recording and CSV fidelity over 100 s at 1/10 kHz. |

Screenshots: `S7_SCOPE_PNG`, `S7_PHASE_PORTRAIT_PNG` and `S7_PHASE_TRAJECTORY_3D_PNG` save the viewer from the corresponding `s7studio --*-check` run. Without `QT_QPA_PLATFORM=offscreen` (on a desktop session) the 3D view is rendered too.

## Manual visual test plan

Automated tests cannot judge rendering, interaction feel or GPU backends. Check on each platform build (Linux desktop, Windows):

1. **Scope** — open `examples/2int_osc.s7diagram`, run 10 s at 1 kHz, open `scope_1`: a sine over 0–10 s with legend `v`. Left-drag selects a range, the wheel zooms about the cursor, and middle-drag or the scroll bar pans. **Time range…** accepts exact start and end times. Manual navigation turns off **Fit full run**. **Auto Y** fits the values in the current time window. Save Run, rerun, Open Run: the comparison is translucent and thinner, with a dashed legend swatch. Resize and maximize: no clipping, labels readable.
2. **Several Scopes** — a diagram with two Scope observers: each window shows only its own channels; closing one leaves the other running.
3. **Phase Portrait** — `examples/2int_osc_phase_portrait.s7diagram`, 10 s at 1 kHz: a slowly widening circle; axis titles are the X/Y probes; wheel/drag work; Clear empties it; reopening after closing shows the same trace. At 100 kHz the status says every Nth point is drawn.
4. **3D Phase Trajectory** — `examples/3int_helix_phase_trajectory.s7diagram`, 10 s at 1 kHz: a continuous rising helix with a red newest-point marker. Drag rotates, wheel zooms, **XY** shows a circle from above, **XZ**/**YZ** show sine-like side views, **3D** resets. Tick labels and axis titles stay readable from any angle.
5. **Live update** — run continuously and watch all three viewers update without stalling the editor; pause/resume/stop and reset behave as for the Scope.
6. **Diagram switch and shutdown** — with viewers open, open another diagram (viewers close) and quit Studio (no crash, no QML warnings on the console).
7. **High DPI** — at 150–200 % scaling, lines and text are sharp and sized consistently.
8. **Windows** — the packaged `dist/s7-windows` runs the above on Windows (Direct3D); Wine is not a rendering reference.

## Known limitations

- Qt Graphs 2D line series have no dash patterns; Scope comparison overlays are told apart by translucency, width and the legend swatch instead of dashes.
- Drawn-point caps (Phase Portrait 200,000, 3D 500,000) bound rendering work; source-backed exports are independent of display trimming.
- Time-view preparation now runs off the UI thread. The Linux GUI workflow keeps a 10 ms UI timer responsive during 30 seconds at 100 ksample/s plus 5 seconds unthrottled (8 channels); under Xvfb/software rendering its worst timer gap was 90 ms. This is a responsiveness check, not a plot-throughput or input-to-photon guarantee. A separate 30-minute synthetic acquisition soak completed at about 828,700 samples/s using one CPU core, with 33 MiB peak RSS and the fixed 20 MiB reservation. That backend soak does not exercise a runtime graph or Qt rendering. GPU desktop and native Windows rendering still need manual qualification (test 5).
- Offscreen QML/geometry checks do not establish 3D rendering; the separate Xvfb GUI suite checks actual pixels/camera behavior when OpenGL works.

## Run notification isolation

MainWindow invalidates a generation before disconnecting and joining a retiring
worker on start/reset/document replacement. Queued callbacks retain the previous
generation and are ignored. This applies to samples, progress, status, completion
and logs; document replacement closes viewers only after worker retirement.
The document-safety regression queues worker notifications without pumping GUI
events, replaces the document and verifies those callbacks cannot reach the UI.

## Automated rendered GUI checks

[STUDIO_GUI_TESTING.md](STUDIO_GUI_TESTING.md) documents the native Linux
Qt Test/Qt Quick Test suite (`ctest -L gui`). It exercises actual viewer windows
and the production QML scenes under Xvfb/OpenGL, including nonblank trajectory
pixels and camera interaction. Unavailable OpenGL is explicitly skipped for the
dedicated 3D gate; successful QML loading alone is not a rendering pass.

New-run isolation uses `ObservationViewer::beginRun`: phase viewers clear their
history and partial coordinates, while Scope may move its preceding recording
into a labelled comparison without copying its full spill history. MainWindow
freezes observer types/probe bindings, validates sample-batch run IDs and rejects
opening changed observers against old results. See the local-run lifecycle
contract in STUDIO_DIAGRAM_EDITOR.md. Authoritative capture now precedes the preview mailbox; preview losses do not make captured results incomplete. Storage failures remain explicit run failures.

## Observation data and presentation separation (O1a/O1b)

`observation/ObservationSource` is a QtCore-only run data journal, usable
with QCoreApplication and no windows. It owns one run ID, stable channel IDs,
step/model-time/value records, delivery-loss count and storage-error status.
Memory is bounded (20,000 records by default); subsequent records spill to a
private temporary file. Reads are bounded pages in production order (4,096 by
default, hard maximum 16,384). Private spill files are not a portable interchange
format. A storage error stops further retention, fails the run and remains explicitly incomplete.

`LocalSchemaRunner` owns authoritative capture; `ObservationSession` also supports standalone delivered-data ingestion. In both modes, retained const handles keep an old
run alive without changing it when another run starts. The manager hosts window instances and accepts the runner's const source; standalone delivery also does not create hidden windows. Window creation occurs only through ensure/open. Windows receive a
const source and explicit role/channel bindings; prefix/suffix interpretation is
confined to the diagram-to-binding adapter in ViewerManager. New viewers consume
bounded pages through the common ObservationViewer implementation. Reopening a
destroyed window replays retained source history. Existing instances refresh at
bounded intervals; a large history may take multiple turns to display.

ScopeRecording is now a disposable display/import/comparison projection, not the
owner of delivered results. Scope save/export rebuilds its projection from the
source, independently of display replay progress. Phase exports use the shared
step aligner and source data, not trimmed plotted trajectories. The raw source
also offers window-independent CSV export with run/channel/step/time identity.
Explicit save/export and Scope comparison archival currently perform synchronous
paged scans; making these user operations asynchronous is follow-up responsiveness
work, separate from bounded periodic display updates.

Clear display advances only that view's presentation cursor; it does not delete
recorded data. Creating another view or exporting can still access it. Diagram
replacement releases the session, while externally retained source handles remain
valid. Closing/hiding a window does not control capture. Source and presentation
limits are separate: a trimmed phase plot is not the complete source history.

The distributor appends to the authoritative recording before notifying the
recorded viewers. A slow storage write can back up the sample-block ring.
All selected probes are validated before stepping; complex-valued outputs are
rejected with an actionable error. F128 scalar recordings retain binary128
values in memory, in spilled history and in CSV exports. Views and interactive
analysis use binary64 display values. Other real scalars use binary64 storage
with source-type metadata. Source records preserve run/channel/64-bit step/time.

Scope results containing an F128 series use `.s7scope` version 3. The
channel's `stored_type` selects a little-endian binary64 or binary128 sample
following each binary64 timestamp. Scope still reads version 2 recordings
and writes version 2 for runs with only binary64 storage. Reopened F128
results retain their precision in CSV exports.
Synchronous storage backpressure reduces wall-clock throughput, not model rate.
Run completion flushes storage before publishing success; write/flush/runtime
failures preserve an incomplete prefix. Temporary capture is not crash-durable.

Preview drops are reported as skipped updates, independently of capture status.
The raw/aligned observation CSV formats include a JSON metadata comment with
run identity, source/stored channel types, capture state and errors. Scope results
include run/channel step-range provenance in their JSON header. Scope CSV retains
its existing interchange layout; use .s7scope or observation CSV for completeness
metadata. N1a derives local recording time directly from step/rational rate (see
SIMULATION_MODEL.md); N1b now retains immutable requested/effective model provenance in sources and
Scope v2 results, with read-only Run details for current/imported runs. External
input histories and cross-platform reproduction remain separate work.

`s7studio_observation_source` tests window-free paging/spill and run handles;
`s7studio_observation_capture` withholds preview delivery to force 20,000 dropped
updates while verifying all 220,000 authoritative samples and complete saved
results. It injects partial disk-full writes and final-flush failure, verifies
incomplete saved metadata/recovery, and rejects complex/invalid probes before
stepping. Actual disk exhaustion is not claimed; failures are deterministic I/O
injections. Performance-envelope and asynchronous bulk-operation work remains.

Retained comparison runs belong to the observation session, including runs for
which no window was ever opened. Explicit comparison bindings are passed to a
viewer when it opens. Removing comparison traces clears their presentation;
session-owned raw history remains until diagram replacement/shutdown. Imported
comparison files have their own projection lifetime. Creating a new window may
replay session comparisons; clearing plots is not a delete-recording operation.


### Units, run identity and keyboard navigation

A probe's supplied display unit is frozen with the run and used in Scope
legends, saved comparison legends and phase axes. Diagram observer links inherit
the unit of a named output probe on the same source port. Missing units stay
explicitly unspecified; names are never used to guess units. Scope uses one
shared numeric y-axis and explicitly labels mixed-unit overlays; it does not
convert units or imply that charge, current and voltage share a dimension.

All source-backed viewers show current run ID and capturing/completed/stopped/
INCOMPLETE state, with loading, preview-skip and capture-error details retained.
A completed source may still be loading its presentation history. Comparison
labels remain separate, with incomplete imported runs visibly marked.

Focus a 2D plot to use Ctrl++ (or Ctrl+=) and Ctrl+− for zoom, Ctrl+] and Ctrl+[
to zoom the time (horizontal) axis only, arrow keys for pan and Home to fit all
data. In Scope's Time tab, right-click the plot for **Set time range…** and
**Fit full run**. With **Auto Y** on, left-drag selects time and the viewer
fits Y to that interval. Turn **Auto Y** off to select both axes with a box.
In Scope and Live Oscilloscope, hovering near a drawn trace shows a value
box beside the pointer with the stored sample values and rings the samples.
Mouse wheel/drag remain supported; these actions only change the view. Scope
separates display controls from result save/open/comparison controls. Clear
display does not delete authoritative captured results. Phase/3D status occupies
a separate wrapping row so lengthy error messages do not crowd control buttons.

## Rectangular real and complex surfaces

`Surface3D` and `ComplexSurface3D` observe explicit X/Y coordinates, cell index,
columns, rows, active, and real height or Re/Im function values. `GridScan`
emits the six coordinate/identity signals, X fastest, one cell per logical
step. Its `type` selects F64 or F128 for X and Y. Cell index, dimensions and
the active flag retain their F64 ports and carry exact bounded integers.
Dimensions are bounded to 513 per axis. Geometry uses only triangles
whose vertices have finite captured values; missing cells remain holes.

The full windows share `SurfacePlotView` with bounded recent-cell dock previews.
Surface, wireframe and heatmap presentations include camera presets, numeric
cell inspection and color legends. Complex hue encodes phase; zero is gray
because its phase is undefined. Height can show magnitude, real/imaginary part
or log(1+|w|). Axis scaling is automatic and independent. Clear only clears the
presentation; reopening replays retained capture. Raw CSV includes explicit
cell identities and source provenance.

See the [real gallery](../examples/surfaces/README.md) and
[complex gallery](../examples/complex_functions/README.md). Fixed axis/height-color ranges, contours, equal numeric aspect and versioned
multidimensional save/open are available. See [analysis testing](STUDIO_ANALYSIS_TESTING.md).

## Impulse frequency response

`FrequencyResponse` observes a real input/output pair. After a complete record
has loaded, the highlighted **Analyze captured impulse** estimates the response
in the shared analysis pool. Completed records of up to 8,192 pairs are analyzed
automatically when their visible window is opened or their capture finishes.
The capture must contain exactly one nonzero input sample,
uniform gap-free model sampling and zero initial output. The current bound is
65,536 pairs. The actual pulse height normalizes the response, preserving direct
feedthrough and causal delay. No Hann taper or one-sided amplitude doubling is
applied. A finite record remains an estimate; sufficient decay and LTI behaviour
are experiment assumptions, not properties inferred by the viewer.

Bode gain/phase, Nyquist, Nichols and a frequency/Re/Im trajectory share a numeric
frequency cursor. Bode uses the explicitly labelled coordinate log10(f / 1 Hz).
Phase is unwrapped by default; disabling **Unwrap phase** shows principal phase
with curve breaks at wrapping. Zero response has undefined
phase. A positive explicit gain reference controls dB conversion. CSV export
preserves frequency, complex values, pulse normalization and source provenance.
The [impulse examples](../examples/frequency_response/README.md) exercise gain,
three-sample delay and the reusable RC schema.


## Time-frequency maps and portable results

`TimeFrequency` provides STFT and Morlet CWT through the shared analysis pool,
with explicit support masks, original-input freeze/reanalysis, follow mode,
heatmap/3D/wireframe presentations, linked trace/slice inspection and full result
export. Result files store the original input, complex coefficients, coordinate
arrays, validity and transform/run metadata. Import validates before replacing
a displayed result. A heavy-job reservation prevents concurrent large matrices;
rendering selects at most 513×513 cells while inspection/export retains full data.
The blue **Analyze / freeze** action is the primary manual operation. Small
completed captures (up to 8,192 samples) are analyzed automatically once their
source history has loaded, using a conservative additional workload bound for
CWT. Larger jobs stay manual; an empty-state message explains how to create the
map. Automatic work runs on the shared pool, obeys visibility/cancellation, and
does not recreate a display after Clear. A one-frame STFT remains visible as a
heatmap band.
STFT exposes a hop in samples (1…N), reset to N/2 when FFT size changes and
restored from saved results. Its boundary metadata states that only full
windows are returned, without zero extension. Map and slice units agree;
imports validate hop, coordinates and frozen-input frame count before staging.
Heatmap preparation and cursor selection use numeric coordinate centers,
including nonuniform axes; area filtering preserves narrow features on
reduction. The renderer's applied grid can be inspected read-only, separately
from a pending preparation request.
Reanalysis preserves the last valid plot until a replacement succeeds. Analyze /
freeze selects the latest capture, while transform-setting changes reuse the
frozen input. Switching to Input trace cancels derived work without leaving the
analysis action disabled. An imported result without saved input remains
viewable, with reanalysis controls disabled; retired jobs cannot replace it.
See [time-frequency examples](../examples/time_frequency/README.md) and the
[testing guide](STUDIO_ANALYSIS_TESTING.md) for normalization and limits.

Time dock previews label a shared selected unit directly (including normalized
unit `1`). Mixed selected units are identified as mixed and refer to the channel
legend; missing units remain explicit. Changing the channel subset updates the
unit label as well as the plotted traces.
