# Bundled examples

For direct links to every diagram, see the
[complete examples index](../examples/README.md).

Choose a model below with **File → Example Diagrams…**, or open a saved
`.s7diagram` with **File → Open Diagram…**. Set Run
Configuration as described in its article, and double-click the named observer
after starting the run. The Linux package stores diagrams and their notes in
`usr/share/s7/examples`, relative to its installation directory. All articles
listed here are embedded in Help and remain available offline.

The original S7 design was inspired by William McC. Siebert's
[*Circuits, Signals, and Systems*](https://mitpress.mit.edu/9780262690959/circuits-signals-and-systems/),
MIT Press. Planned book adaptations will cite the edition, chapter, page and
example/problem identifier in their own notes. Existing diagrams are not
attributed to particular book examples without checking the source text.

Start with the **linear response laboratory** for reference-qualified examples.
Other families demonstrate techniques and have the limits below. Changing a
parameter, rate or duration moves outside a qualification unless its article
explicitly covers that change. There is no global numerical solver: dynamics
are explicit integrator and function/state networks.

For repeated trials, open the [sweep runs guide](../examples/sweeps/README.md).
The [RLC guide](../examples/frequency_response/README.md) covers resonance
and Q over component values and Bode measurements across stepped sine
frequencies.

## Starter and viewer demonstrations

- `demo1.s7diagram`: an introductory diagram for learning the editor and local
  run workflow, available through **File → Example Diagrams…**. The embedded
  startup demonstration remains the fallback when no recent diagram opens.
- `2int_osc.s7diagram`: a two-integrator oscillator; inspect the Scope and
  observe forward Euler's outward amplitude drift.
- [Gauss–Legendre oscillator](../examples/2int_osc_gauss_v2.s7diagram): the same
  connected ideal-integrator equations with the production coupled
  fourth-order method. Its two temporary stages are not diagram states.
- `symplectic_osc_live.s7diagram`: an Euler–Cromer oscillator showing
  position and velocity on a two-channel Live Oscilloscope; its amplitude
  stays bounded, while forward Euler in `2int_osc` (its `live_1`) slowly grows.
- `demo_diagram2.s7diagram`: a 2 Hz sine plus white noise from the `s7noise`
  plugin on a Live Oscilloscope with an automatic rising-edge trigger. Run 10
  seconds at 1 kHz and adjust the trigger level and hysteresis.
- [2D phase portrait](../examples/2int_osc_phase_portrait.md): the same
  oscillator with X/Y state observation. Run 10 seconds at 1, 10 or 100 kHz;
  compare the almost circular orbit with its time trace.
- [3D helix](../examples/3int_helix_phase_trajectory.md): add a steadily rising
  third state. Run 10 seconds at 1 or 10 kHz, then use XY/XZ/YZ and 3D views.
- `double_pendulum_small_angle.s7diagram` and `double_pendulum_full.s7diagram`:
  top-level coupled/fully nonlinear pendulum demonstrations. The full model
  keeps its four state integrators at the top and builds the angle functions,
  the shared denominator and each acceleration in nested subsystems
  (double-click one to open it); `s7tests_double_pendulum_full_smoke` checks it
  against an independent forward-Euler integration. Use the documented family
  below for bounded reference comparisons; these standalone demos are
  experimental.

## Reference and integrator laboratories

- [Linear response](../examples/linear/README.md): thirteen diagrams comparing
  Euler, Euler–Cromer and selected Gauss blocks for RC charge/discharge, RLC
  step/resonance and a mass–spring–damper release. Default parameters are
  qualified at 1 and 2 kHz;
  run 10 seconds, or 30 seconds for resonance. Watch settling, overshoot and
  timestep refinement against analytical solutions.
- [Nonlinear single pendulum](../examples/pendulum/README.md): three methods
  for a 1.5-radian initial displacement. Run 100 seconds at 1 or 10 kHz and
  compare angle, angular velocity, phase and energy. Symplectic and Trapezoid
  pass stated budgets; Euler is an intentional accuracy-failure baseline.
- [Small-angle double pendulum](../examples/double_pendulum/README.md): nine
  diagrams combine slow/fast/mixed modes with three methods. Run 20 seconds
  and compare the four state channels. Selected reference budgets are covered;
  other settings remain experimental.

## Control and switched systems — experimental

- [PI/PID control](../examples/control/README.md): ten diagrams compare open
  loop, P, PI, filtered PID and PI without anti-windup on a first-order plant
  and DC motor. Run 12 seconds at 1 kHz. Compare reference tracking, saturation
  recovery and load rejection in response and actuator scopes.
- [Buck converter](../examples/buck/README.md): compare fixed duty and PID
  regulation of an ideal 24 V synchronous converter. Run 1 second at 100 kHz;
  zoom near the 0.5-second load step to inspect voltage recovery and ripple.
- [PWM/PID/RLC](../examples/pwm_pid_rlc.md): a related converter with a smoothly
  varying 4–12 ohm load. Run 1 second at 100 kHz and compare switching,
  current, output voltage and load resistance.
- [Relay thermostat](../examples/relay/README.md): heater inertia, hysteresis
  and a cooler-ambient disturbance. Run 1,200 model seconds at 10 Hz; compare
  the normal and narrow hysteresis bands in temperature/heater/relay scopes.

## Nonlinear dynamics — experimental

- [Van der Pol oscillator](../examples/van_der_pol/README.md): nonlinear
  damping creates a limit cycle. Compare mu=1 Euler/Symplectic diagrams and
  the stronger mu=3 Symplectic case; inspect transient and settled oscillation.
- [Lorenz system](../examples/lorenz/README.md): compare a stable parameter
  set with an attractor. Observe three coupled states; long chaotic trajectory
  agreement is not a numerical accuracy claim.
- [Lotka–Volterra](../examples/lotka_volterra/README.md): predator/prey cycles,
  equilibrium, a nearby initial state and faster prey growth. Watch positive
  scaled populations; the faster-growth case uses a smaller timestep. These
  models are illustrative and are not fitted to a real ecosystem.

## Signal processing and measurement — experimental

- [Spectrum references](../examples/spectrum/README.md): bin-centered tones,
  a two-tone sum with DC and an off-bin tone with known FFT amplitudes. Run 4
  seconds at 1024 Hz and compare the recording Scope's Spectrum tab with the
  Live Oscilloscope's.
- [Phase-locked loop](../examples/pll/README.md): ideal phase-domain PLL
  acquisition, a 20→22 Hz frequency step, a phase step, and an out-of-range
  35 Hz reference. Run 6 seconds at 1 kHz; compare phase error, tuning control
  and frequency estimates. The detector receives phase directly.
- [Live AM/FM oscilloscope examples](../examples/signal_measurement/README.md):
  bounded continuous inspection, duration changes, freeze and raw hover values.
  Each Scope has a LiveOscilloscope (`*_live`) on the same signals for bounded continuous inspection.
- **Live FFT demonstration:** open
  `signal_measurement/am_coherent_detection.s7diagram`, run **2 seconds at
  12800 Hz**, and open `carrier_live`. In Spectrum, select `carrier_live/carrier [1]`;
  N=4096 and the default Hann window give a **100 Hz**, amplitude **1** carrier.
  See [FFT controls and interpretation](STUDIO_SPECTRUM.md).
- **Live XY and delay demonstration:** open
  `signal_measurement/iq_correlation_live.s7diagram`, run **8 seconds at 1024 Hz**,
  and open `iq_scope`. I/Q gives a unit circle in Constellation / XY. In Correlation,
  select A=I, B=I_delayed_6, N=4096 and maximum |lag|=16: the peak is **+6 samples**
  (**0.005859375 s**). All three channels use bounded live acquisition with no
  full-run recording. See [XY/correlation controls](STUDIO_PAIR_ANALYSIS.md).
  For [cursors and export](STUDIO_WINDOW_INSPECTION.md), pin Time, select indices
  0 and 4095, then measure I/Q RMS near `1/sqrt(2)` V. Export the frozen JSON/CSV;
  display gain/offset and later retention changes do not alter its raw values.
- [AM/FM and RMS](../examples/signal_measurement/README.md): coherent AM
  detection, FM frequency estimation, a sine-amplitude RMS step and a signed
  DC RMS step. Run 2 seconds at 10 kHz. Inspect startup transients, detector
  delay and measurement windows. AM uses a shared coherent carrier.

The [numerical validation matrix](NUMERICAL_VALIDATION_MATRIX.md) is the
authoritative classification. The family articles provide filenames,
parameters, initial conditions, observer names and interpretation details.

## Mathematical surface galleries

The [real surface gallery](../examples/surfaces/README.md) includes plane, bowl,
saddle, Gaussian, wave and radial sinc diagrams. The
[complex gallery](../examples/complex_functions/README.md) includes identity,
square, inverse and rational functions with phase coloring. Run at 1 kHz for
5 model seconds and open the surface observer.

The [impulse frequency-response laboratory](../examples/frequency_response/README.md)
provides gain, delay, RC, RLC and mass–spring–damper experiments. Run for 2
seconds at the diagram's saved rate, open the response observer and analyze the
completed impulse capture to inspect linked
Bode, Nyquist, Nichols and 3D views.

The [time–frequency laboratory](../examples/time_frequency/README.md) has eight
STFT/Morlet CWT diagrams for tones, transients, resonance and PLL acquisition.
Open the map observer and analyze a completed capture or follow a bounded live
window; the family guide gives rates and expected ridges. Its
[Waterfall example](../examples/time_frequency/waterfall_psd.md) feeds a vector
wire into the optional s7spectral `VectorPSD` and shows the spectrum history.
The [Video Player example](../examples/video/video_patterns.md) plays
`TestPatternFrame` video-frame vectors.

The [analysis-element examples](../examples/analysis_elements/README.md) exercise
Fourier and causal wavelet coefficients inside the graph using their optional
plugins and explicit C64-to-Re/Im adapters. Canonical JSON versions are included
under `s7runtime/examples/` and executed by the SDK smoke check.
