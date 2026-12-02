# S7 Studio in action

Thirteen screenshots from the current S7 source: bundled examples covering
nonlinear dynamics, feedback control and signal processing, the integrated
mathematical help, and a [spectrum analysis](#spectrum-analysis) section with
recorded spectra, time–frequency maps, a frequency response and a live
microphone analyzer. These are actual Studio windows and runs on Studio's
embedded node; no separate runtime service is needed. The 0.1.2 release
archives are an earlier preview; images 01–06 and 08–12 were captured from
the `v0.2.0-rc1` code.

To reproduce them, choose **File → Example Diagrams…**, open the named diagram,
and set the duration and rate in **Run Configuration**. Double-click an observer
in the diagram to open its window. **Scope** displays recorded signals;
**Live Oscilloscope** provides bounded live acquisition with Time, Spectrum,
Constellation / XY, and Correlation views. A finished run remains available
for inspection.

## README overview: the Lorenz model and its observers

**Layout approved, 2026-11-20:** the usual right-hand observer previews remain
visible, with the full 3D viewer slightly overlapping the main window below them.

![Lorenz causal block diagrams with two recorded Scope previews on the right and a floating 3D attractor viewer below them, all in one actual Studio session.](07-lorenz-overview.png)

The main README shows **one captured Studio desktop**: the diagram viewport
contains the base and nearby-initial-condition networks, and the right-hand
**Observers** panel shows their three-channel Scope previews over the recent
recorded interval, **38.976–40 model seconds**. The floating **3D Phase Trajectory**
window displays the base network's full butterfly attractor. Its position below
the previews keeps both time plots visible. The windows were arranged before
capture; the image is not a montage of separate plots.

This is the bundled `lorenz/lorenz_attractor.s7diagram` after a successful
**40-model-second run at 4 kHz**, with sigma=10, rho=28, beta=8/3 and base initial
state (1,1,1). The capture verifies 160,000 trajectory points, three Scope
channels and no source capture loss/storage failure. The observers display the
completed recording. Notices about skipped preview updates concern screen
refresh, not dropped recorded samples. The linked
[model guide](../s7l2/examples/lorenz/README.md) gives the equations, independent
numerical checks and limits; the screenshot illustrates the workflow.

The system comes from Edward N. Lorenz,
[“Deterministic Nonperiodic Flow”](https://journals.ametsoc.org/view/journals/atsc/20/2/1520-0469_1963_020_0130_dnf_2_0_co_2.xml),
*Journal of the Atmospheric Sciences* 20(2), 130–141 (1963).

### Overview capture provenance and reproduction

Captured 2026-11-20 from source revision `609d38e`, using the Release application
libraries and a local capture-only extension of the existing GUI workflow.
No runtime, numerical or viewer implementation was changed for the image.
It uses a private 2400×1600 Xvfb display with Openbox window decorations,
Qt 6.11.2 and Mesa llvmpipe. The dedicated Lorenz row passed with no failures
or skips, including the 160,000-point and recording-integrity checks.
The maintainer reviewed this exact image before committing it.

The local helper, logs and original captures remain outside Git under
`/var/tmp/s7-readme-layout-2026-11-20/`. The published image is the approved
`lorenz-overview-proposed.png` from that directory, copied without image edits.
Its SHA-256 is:

```text
d10c7710b6051443e5518381d7a65fd3ba8ec38f4c6b67a80b166b30e27f89d0
```

To reproduce the composition in Studio:

1. Open `lorenz/lorenz_attractor.s7diagram` and run **40 seconds at 4 kHz**.
2. Show **Observers** (**Alt+3**) on the right. Choose the `base_scope` and
   `nearby_scope` previews and leave both expanded until they show recorded data.
3. Use **Fit Diagram to Window** (**Ctrl+8**) to show both networks.
4. Open `base_trajectory`, wait for the completed recording, and select **3D**.
   Adjust the camera zoom so the entire attractor and axis labels fit.
5. On a 2400×1600 desktop, place the main window near the upper left at
   approximately **1840×1150**, with an approximately **480-pixel** observer
   panel. Place the **810×625** 3D window near **(1560, 930)**, below the previews
   and slightly overlapping the main window. Capture the desktop in one image.

Inspect the resulting PNG before replacing `07-lorenz-overview.png`. The earlier
`S7_README_SCREENSHOTS` workflow still arranges the old tiled overview; this
capture's local helper applies the right-hand-preview layout described above.

## 1. Lorenz attractor: a trajectory in three dimensions

![Lorenz attractor in Studio's 3D phase trajectory viewer, with labeled x, y and z axes and two butterfly-shaped lobes.](01-lorenz-attractor.png)

The **3D phase trajectory** viewer plots the three coupled states of the Lorenz
system. The trajectory winds around two lobes, and the red marker identifies
the newest point. Drag to rotate, scroll to zoom, or use XY, XZ and YZ for
projections. This capture uses a zoomed perspective view after the run and
recorded-history loading have both completed.

**Try it:** open `lorenz/lorenz_attractor.s7diagram`, run **40 seconds at
4 kHz**, then open `base_trajectory`. The diagram also contains a second
network with a slightly different initial state for exploring sensitivity to
initial conditions. This is an experimental teaching model; its long chaotic
trajectory is not a claim of pointwise numerical accuracy.

[Model, equations and numerical checks](../s7l2/examples/lorenz/README.md).

## 2. Buck converter: the editable control diagram

![PID-controlled buck converter diagram in Studio, showing the connected power-stage, feedback-controller and observation elements.](02-buck-diagram.png)

The diagram describes an ideal 24 V synchronous buck converter regulated
toward **12 V**. PWM, explicit current and voltage integrators, and an editable
PID schema form the feedback loop. Gain triangles, signed summing circles and
integrator method codes identify the basic operations. Observation elements expose voltage,
current, switching and load signals. The model is assembled from connected
elements; double-click the PID instance to inspect its internal graph.

**Try it:** open `buck/buck_pid_load_step.s7diagram` and run **1 second at
100 kHz**. The load resistance changes from **8 Ω to 4 Ω at 0.5 s**.

## 3. Buck converter: the recorded Scope response

![Recorded Scope showing the buck converter's output voltage and 12 V reference, including startup and recovery after the load change at 0.5 seconds.](03-buck-scope.png)

The **Scope** window shows the recorded output and reference across the run.
Startup brings the output toward 12 V; the heavier load at 0.5 s causes a dip,
followed by recovery. Zoom into the load transition to inspect regulation, or
into a few switching periods to inspect ripple. Scope retains the recorded
data for later inspection and export.

**Open:** `voltage_scope` in the same buck converter diagram. The example is
an experimental ideal converter model with documented numerical checks, not
a hardware design.

[Converter model, controller and experiments](../s7l2/examples/buck/README.md).

## 4. AM detection: original and recovered messages in Live Scope

![Live Oscilloscope Time view comparing the original 2 Hz message with the recovered message from a coherent AM detector.](04-am-live-time.png)

The **Live Oscilloscope** Time view compares the original **2 Hz** message
with the recovered message. A coherent detector mixes the AM signal with the
same **100 Hz** carrier used by the transmitter, then applies a low-pass
filter. Startup, a small delay and residual carrier ripple in the recovered
trace show the filter's behavior.

**Try it:** open `signal_measurement/am_coherent_detection.s7diagram`,
open `message_live`, and run **2 seconds at 10,000 Hz**, its bundled rate. For this capture,
**Analysis retention → Raw samples / channel** was set to **32,768 before
starting**. The example uses seven bounded live channels and no full-run
recording channels. The Time view also supports continuous runs and freezing
the display for inspection.

## 5. AM detection: measuring the carrier spectrum

![Live Oscilloscope Spectrum view of the 100 Hz carrier using a 4096-point periodic Hann window.](05-am-live-spectrum.png)

The same example's `carrier_live` Live Oscilloscope provides frequency
analysis in the **Spectrum** tab. Selecting the pure `carrier` channel shows the **100 Hz**
carrier with **peak amplitude approximately 1**. The **4,096-point periodic Hann window** at
10,000 Hz gives **2.44140625 Hz bin spacing**; its nearest bin to the carrier
is at **100.09765625 Hz**. The carrier is between bins, so the windowed peak
need not equal its ideal amplitude exactly. The plot shows the useful low-frequency range.
This is the unmodulated carrier channel, whose amplitude is dimensionless.

**Open:** `carrier_live` → **Spectrum**, then choose
`carrier_live/carrier [1]`. The recorded `carrier_scope` offers the same
analysis of the whole run, with the `am_V` and `envelope_V` channels for
inspecting the modulation.

[AM detector and related examples](../s7l2/examples/signal_measurement/README.md)
· [Spectrum controls](../s7l2/docs/STUDIO_SPECTRUM.md)
· [All bundled examples](../s7l2/docs/STUDIO_EXAMPLES.md).

## 6. Mathematical help: block notation and equations

![Studio Help presents the gain, signed sum, product, delay, accumulator and integrator symbols with their MIT and Siebert references.](06-block-symbol-help.png)

Studio's offline help explains the displayed notation, actual recurrences and
initial conditions. The block guide distinguishes S7's current-input accumulator
from Siebert's earlier-input convention and labels each integration method.
The integrator guide covers pole mappings, explicit feedback realizations and
frequency warping, with MIT/Siebert references. Press **F1**, then choose
**Basic block symbols** or **Integrators, delays, and s/z mappings**.

[Integrator guide](../s7l2/docs/INTEGRATORS.md)
· [Block notation and equations](../s7l2/docs/DIAGRAM_SYMBOLS.md).

## Spectrum analysis

### 8. Recorded Spectrum: three bin-centred tones

![Recorded Scope Spectrum of three sines: peaks of exactly 1 V at 32 Hz, 0.5 V at 96 Hz and 0.25 V at 160 Hz.](08-three-tone-spectrum.png)

The recorded **Scope** analyzes a chosen interval of a finished run. Here the
first second of `spectrum/three_bin_tones.s7diagram` (**4 seconds at
1024 Hz**) gives **N = 1024** samples and **1 Hz** bins with the periodic Hann
window. Each tone lies exactly on a bin, so the peak-amplitude spectrum reads
**1 V at 32 Hz, 0.5 V at 96 Hz and 0.25 V at 160 Hz**; the marker list on the
right shows the computed values. The neighbouring `off_bin_tone` example shows
what happens when a 32.5 Hz tone falls between bins.

**Open:** `scope` → **Spectrum** → **Analyze**.
[Spectrum references](../s7l2/examples/spectrum/README.md)
· [Spectrum controls](../s7l2/docs/STUDIO_SPECTRUM.md).

### 9. STFT spectrogram of a chirp

![Time–Frequency viewer: an STFT heat map with a straight ridge rising from 4 Hz to 90 Hz over 8 seconds.](09-chirp-stft.png)

The **Time–Frequency** viewer turns a recorded signal into a map. The chirp in
`time_frequency/chirp.s7diagram` (**8 seconds at 1024 Hz**) sweeps linearly
from **4 to 90 Hz**; the STFT (FFT size 256, hop 128, periodic Hann) shows it
as a straight rising ridge. Magnitudes use peak-tone normalization, so the
ridge is close to the chirp's unit amplitude. The inspector line reads the
coefficient under the cursor; **Export map CSV** saves the full-resolution
result.

### 10. Morlet scalogram: a chirp through a resonance

![Morlet CWT scalogram on a log frequency axis: energy concentrated near 15 Hz around one second, with grey edge regions.](10-resonant-chirp-cwt.png)

`time_frequency/resonant_chirp.s7diagram` drives a second-order plant
resonant at **16 Hz** with the same chirp. The **Morlet CWT** (32
logarithmically spaced frequencies from 2 to 100 Hz) shows the plant output
growing as the chirp crosses the resonance near one second and fading after
it. Grey marks the edges where a wavelet extends beyond the record. CWT
magnitudes are not calibrated tone amplitudes.

**Open:** `map`, then choose **STFT spectrogram** or **Morlet CWT scalogram**.
[Time–frequency laboratory](../s7l2/examples/time_frequency/README.md).

### 11. Frequency response of an RLC circuit

![Response viewer Bode plot of a 5 Hz, damping 0.3 RLC low-pass: the measured (blue) and continuous reference (orange) curves agree up to about 100 Hz and separate toward 512 Hz.](11-rlc-bode.png)

The **Response** viewer estimates a frequency response from a recorded impulse
response. `frequency_response/rlc.s7diagram` (**2 seconds at 1024 Hz**) is a
capacitor-voltage RLC low-pass with natural frequency **5 Hz** and damping
**0.3**. The capture enables the analytical continuous second-order reference
(orange) beside the response measured from the sampled graph (blue) and puts
the cursor at 5 Hz. The two agree up to about 100 Hz, apart from a peak
about 0.5 dB higher at 5 Hz. Toward the 512 Hz Nyquist frequency the sampled
graph (explicit Euler at 1024 Hz) levels off near −72 dB while the reference
falls to −80 dB, and its phase heads to −360° instead of −180°: the expected
difference between a discrete realization and its continuous model. Nyquist,
Nichols and 3D views show the same result.

**Open:** `response` → **Analyze captured impulse**.
[Frequency-response examples](../s7l2/examples/frequency_response/README.md).

### 12. Live Spectrum: a real microphone

![Live Spectrum viewer: 32 LED-style bars on a log frequency axis from 22 Hz to 17 kHz, with peak-hold markers.](12-microphone-live-spectrum.png)

The **Live Spectrum** observer is a bar or curve analyzer for live signals.
`audio/microphone_spectrum.s7diagram` captures the default PipeWire input at
**48 kHz**; this capture is real room sound and voice from the development
host's microphone, with most energy below about 200 Hz. It shows 32
bars on a log axis, a 4096-point FFT, a −90 dBFS floor and peak hold.

**Try it:** open the diagram, choose **Run** (it runs until **Stop**) and open
`analyzer`. [Microphone example](../s7l2/examples/audio/microphone_spectrum.md).

## 13. Fourier synthesis in the SP01 teaching lab

![Five weighted odd harmonics feed summing blocks in Studio. The time plot compares the partial sums with a square wave, and the Scope shows their frequency spectra.](13-fourier-synthesis.png)

Open [SP01 — Build a square wave from smooth tones](../s7l2/education/labs/SP01-fourier-synthesis/README.md) and run two seconds at 128 Hz. Compare the one-, three-, and five-term approximations near a jump. The floating Scope window shows the same run in the frequency domain.

[LinkedIn preview PNG](social/sp01-fourier-synthesis-linkedin.png)

## Captures 01–06 and 08–12: provenance and reproduction

Captured on 2026-12-01 from the `v0.2.0-rc1` code (`402046c`) on Ubuntu
26.04 with Qt 6.10.2 and Mesa llvmpipe, using a private 2400×1500 virtual
display; the maintainer reviewed the images before they were committed.
(The first six were captured on 2026-11-17 from `ec6117b` on Fedora 45.) Capture-only
workflow changes in this update wait for recorded phase history, select the
carrier channel, enlarge windows and set retention/camera framing. The PNGs
come directly from Studio's rendered windows. These examples illustrate
workflows; their linked articles describe the numerical checks and limits.
The capture workflow checks the recorded source for capture loss or storage
failure. Visible notices about skipped preview updates concern screen refresh;
they do not themselves indicate lost recorded samples.

To regenerate the source captures from `s7l2/`:

```sh
cmake --build build --target s7studio_gui_workflows_test s7studio_gui_capture --parallel 2
B=$PWD/build; R=bundledExamplesRunAndRender
S7_README_SCREENSHOTS=1 S7_GUI_EXAMPLES=0/1 \
S7_USABILITY_CAPTURE_DIR=/tmp/s7-readme-captures \
S7_PLUGIN_PATH=$B/s7runtime/plugin_sdk_test/build \
S7_GUI_SPECTRAL_PLUGIN=$B/s7runtime/plugin_sdk_test/build/libs7spectral.so \
S7_GUI_WAVELET_PLUGIN=$B/s7runtime/plugin_sdk_test/wavelet/libs7wavelet.so \
python3 tools/run_gui_test.py --artifacts /tmp/s7-readme-artifacts \
  --capture build/s7studio/s7studio_gui_capture --graphics \
  --screen-size 2400x1500 --timeout 900 \
  -- build/s7studio/s7studio_gui_workflows_test \
  $R:lorenz/lorenz_attractor.s7diagram $R:buck/buck_pid_load_step.s7diagram \
  $R:signal_measurement/am_coherent_detection.s7diagram \
  $R:spectrum/three_bin_tones.s7diagram $R:time_frequency/chirp.s7diagram \
  $R:time_frequency/resonant_chirp.s7diagram $R:frequency_response/rlc.s7diagram \
  helpAndAbout
```

The plugin paths are those of a build tree after `ctest -R s7spectral_sdk_smoke`.
Image 12 opens the real default microphone, so it has its own opt-in test.
`run_gui_test.py` gives the test a private runtime directory; point PipeWire
at the session's socket. It saves every view every 2 seconds for 20 seconds:

```sh
PIPEWIRE_RUNTIME_DIR=$XDG_RUNTIME_DIR \
S7_GUI_HARDWARE_CAPTURE=audio/microphone_spectrum.s7diagram \
S7_USABILITY_CAPTURE_DIR=/tmp/s7-mic-captures \
python3 tools/run_gui_test.py --artifacts /tmp/s7-mic-artifacts \
  --capture build/s7studio/s7studio_gui_capture --graphics --screen-size 2400x1500 \
  -- build/s7studio/s7studio_gui_workflows_test hardwareExampleCapture
```

Choose the named viewer captures from those directories: 01
`lorenz_lorenz_attractor-PhaseTrajectory3D-base_trajectory-view.png`, 02
`buck_buck_pid_load_step-studio.png`, 03 `…-Scope-voltage_scope-Time.png`,
04 `…-LiveOscilloscope-message_live-Time.png`, 05
`…-LiveOscilloscope-carrier_live-Spectrum.png`, 06 `basic-symbols.png`, 08
`spectrum_three_bin_tones-Scope-scope-Spectrum.png`, 09
`time_frequency_chirp-TimeFrequency-map-STFT.png`, 10
`time_frequency_resonant_chirp-TimeFrequency-map-Time–frequencymap.png`
(the CWT), 11 `frequency_response_rlc-FrequencyResponse-response-Bode.png`
and 12 one `audio_microphone_spectrum-LiveSpectrum-analyzer-Bars-NN.png`. Inspect every PNG before replacing the published
files. The test report records run failures, skipped graphics and plot-range
problems; a screenshot alone is not numerical validation.
