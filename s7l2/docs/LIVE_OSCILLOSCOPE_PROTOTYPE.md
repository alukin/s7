# Live oscilloscope prototype

This prototype provides bounded **Time**, **Spectrum**, **Constellation / XY**
and **Correlation** tabs from the [live oscilloscope design](LIVE_OSCILLOSCOPE_DESIGN.md).
Shared [cursors, measurements and JSON/CSV export](STUDIO_WINDOW_INSPECTION.md) are
available. [Auto/Normal/Single edge triggering](STUDIO_TRIGGERING.md) stabilizes
periodic Time traces. Saved workspaces and operational qualification remain incomplete;
the presence of four tabs does not establish the ADI OSC parity milestone.

## Try it

1. Build Studio and open `examples/symplectic_osc_live.s7diagram` for a stable
   two-channel oscillator; the forward-Euler `2int_osc.s7diagram` has a
   `live_1` beside its recording Scope. For multichannel work, use
   `examples/signal_measurement/am_coherent_detection.s7diagram` or
   `fm_frequency_detection.s7diagram` at 10 kHz: each Scope there has a
   LiveOscilloscope (`*_live`) on the same seven channels.
2. Double-click the `live_1` observer. Alternatively, add **Observers → Live
   oscilloscope (prototype)** to a diagram and wire signals to its `+` input.
3. Start a run. Run Configuration offers **Run continuously until stopped** and
   reports the live and full-recording channel counts.
4. Set **Time / div (s)** to choose the visible model-time span across ten
   divisions. The default is 20 seconds, with a fitting scale for shorter
   finite runs. **Fit run** chooses a scale for the configured duration. A
   manual setting carries across reruns and changes of `dt` while the viewer
   stays open. Endpoint and extrema selection bounds the rolling overview to
   at most 4,096 original sample positions.
   **Analysis retention** has a separate **Raw samples / channel** field and
   duration for full-rate FFT/correlation input and sampled trigger capture.
   Scientific notation is accepted; raw duration rounds up to complete intervals.
5. Hover over the plot. The displayed frame is held while the pointer is over
   the plot, and a vertical cursor snaps to the nearest retained sample. Readout
   shows run, step, model time, raw value and supplied unit.
   Select the readout text to copy it. Moving out resumes live updates.
6. **Freeze display** holds that frame while acquisition continues. Wheel zoom
   and drag pan also freeze it. **Resume and fit** returns to the latest window.
   Hover or focus the compact action icons to see their names and descriptions.
   Display gain, offset and visibility do not modify captured values.

For analysis, choose **Spectrum** for a real channel or I/Q pair, or
**Constellation / XY** for same-step X/Y dots, lines or density. **Correlation**
compares A and B; a positive lag means B occurs later. These tabs consume retained
raw values, independently of Time-tab gain/offset. FFT and correlation need N
consecutive retained samples; **Filling** means more samples or a smaller N are
needed. See [FFT controls](STUDIO_SPECTRUM.md) and
[XY/correlation controls](STUDIO_PAIR_ANALYSIS.md).

Only the visible tab of a visible, non-minimized window runs analysis. Hidden
tabs stop polling and cancel queued work. Acquisition continues while the window
is hidden or minimized; returning analyzes the retained window, restarting FFT
averages/hold and XY persistence. Desktop focus changes alone do not suspend a
visible window. Try `examples/signal_measurement/iq_correlation_live.s7diagram`
at **1024 Hz for 8 seconds**: I/Q forms a unit circle, and correlation of I against
I_delayed_6 peaks at **+6 samples** with N=4096 and maximum |lag|=16.

The example uses explicit Euler integrator networks, like the original
`2int_osc.s7diagram`. Its amplitude growth is the known numerical behavior of that
example, not an oscilloscope fault. Unthrottled simulation can advance model time
much faster than wall time. Use a finite run or Studio's simulation pause to inspect
later stages without implying real-time pacing.

## Retention and precision

There are at most eight live channels **across all live workspaces in a run**.
Each workspace retains 2–65,536 positions per channel, default 4,096. Capacity can
change during a run or while paused. Shrinking discards old history; growing fills
forward and never resurrects discarded history. Settings survive reruns while the
same viewer instance exists, but are not saved in the diagram yet. A duration
setting requires an attached run so its rational model rate is known.

Each ring reserves twice the maximum logical positions before stepping starts.
The spare physical history lets a snapshot copy 256-frame chunks while the producer
continues. No worker allocation or whole-window copy occurs during resize. The
worst reserved ring/capture-bank allocation under the aggregate eight-channel limit is 48 MiB (eight
single-channel workspaces, including two fixed trigger capture banks per workspace); this excludes bounded display snapshots, Qt/GPU data
and schema provenance. Logical retention is independent of the fixed reservation.
Snapshots whose physical data is overwritten during copying are discarded and
retried on a later refresh, with an explicit status message.

Live-only probes never create the runner's full-run journal or preview mailbox
traffic. Existing Scope, phase and named-probe recording remains enabled as before;
its disk usage can grow in continuous operation. A shared output is read once per
step and routed to the requested sinks. Closing a live viewer leaves its bounded
acquisition running; reopening shows the current retained window. Reset detaches
old sources and clears the display. A frozen frame survives ring wrapping/resizing.

Hover uses original binary64 values retained in the Time envelope, including
its channel extrema. Full-rate analysis uses a separate raw sample ring.
Time-envelope exports identify the selection, and its point statistics do not
claim full-rate signal mean or RMS. Hover values and times are shown with five significant digits. Stored samples
and exports retain their full precision; presentation rounding does not alter them.
Time reduction retains bucket endpoints and extrema in chronological order, so
single-step spikes remain visible. The current renderer suppresses a channel's
trace if the frame contains gaps or nonfinite values, reports why, and still allows
raw inspection; segmented traces are follow-up work.
If display gain or offset overflows, the affected trace is also hidden with an
explicit message; reducing the display settings restores it without changing raw
samples.

## Current limits

- The [Spectrum tab](STUDIO_SPECTRUM.md) now supplies real/IQ FFT analysis,
  windows, amplitude/power/PSD, referenced dB, power averaging and peak hold.
  [Constellation / XY and Correlation](STUDIO_PAIR_ANALYSIS.md) supply same-step
  pairs, model-step persistence/density and normalized linear correlation.
  [Paired cursors, inclusive region statistics and frozen-window JSON/CSV export](STUDIO_WINDOW_INSPECTION.md)
  share the displayed input. [Sampled edge triggers](STUDIO_TRIGGERING.md) operate
  at the producer's full rate, independently of rendering. Saved workspaces,
  window import and image export are not implemented here. Trigger interpolation
  and advanced trigger types are not supplied.
- One shared numeric Y axis; supplied units remain explicit. No implicit conversion
  or separate unit lanes. Colors are assigned automatically.
- Plot refresh is capped near 30 Hz. Snapshot copying and Time-trace reduction
  run on the bounded worker pool shared with FFT, XY and correlation. Qt Graphs
  series updates remain on the UI thread. A polling update lets the active
  frame preparation finish before it requests another snapshot. An unchanged
  rolling capture skips the redraw. Inactive tabs do no analysis. Local
  simulations check the 20 ms sample-block deadline after each completed step,
  so a slow model can publish a partial block during a run.
  A Linux Xvfb workflow ran the visible 8-channel Time view for 30 seconds at
  100 ksample/s paced plus 5 seconds unthrottled; a 10 ms UI timer's maximum
  observed gap was 90 ms. A separate 30-minute synthetic acquisition soak
  processed 1.492 billion samples at 828,717 samples/s, used 1.001 CPU cores,
  peaked at 33 MiB RSS, and retained its fixed 20 MiB acquisition reservation.
  That soak measured only the synthetic acquisition and snapshot backend. It did
  not exercise runtime graph execution or Qt painting. Throughput, native desktop
  rendering and Windows rendering still need qualification.
- The prototype does not claim full design completion or ADI OSC parity.

## Verification

`s7studio_live_oscilloscope` covers multiple physical ring wraps, coherent concurrent
snapshots/resizing, exact rational duration boundaries, extrema preservation, raw
hover precision, redraws on acquisition advances, journal-free live capture,
mixed recording, pause/resume/stop/rerun, freeze, resize while frozen and viewer
destruction/reopen. `s7studio_observation_capture` checks partial-block delivery
during a slow run. The native GUI workflow
suite opens the example through Studio, changes acquisition settings, drives actual
mouse hover through QML, and exercises freeze/resume/reset.

Use `cmake --build build-release --target build-tests` then
`ctest --test-dir build-release -R 's7studio_(live_oscilloscope|gui_workflows)' --output-on-failure`.
Rendered GUI tests require Xvfb/OpenGL on Linux. Offscreen data/QML tests alone do
not establish correct on-screen rendering.
