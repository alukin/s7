# S7 0.2.0 — release candidate 1

**Release candidate `v0.2.0-rc1`, 2026-12-01.** The 0.2.0 release gates are
rerun on this source. The tag first pointed at `332a170`. On the same day it
was moved twice: to `402046c` for the Windows fix `538d5e0`, then to the
commit that adds this sentence, for two Studio fixes (`s7studio --help`
opened a window instead of printing help, `e63e4c9`; a redisplayed Bode plot
could lose its measured curve, `1f84c0a`). Since `332a170` the code changed
only in that Windows compile option and in Studio, so the runtime, node and
library results on `332a170` still apply; the Linux and Wine suites were
rerun on the final code (see
[Verified on this candidate](#verified-on-this-candidate)). It becomes 0.2.0 only when the qualification under
[Still open](#still-open-before-020) passes; until then the latest release is
the [0.1.2 preview](RELEASE_0.1.2_NOTES.md). The
[release contract](RELEASE_0.2.0.md) defines the scope and the
[work plan](RELEASE_0.2.0_WORKPLAN.md) records each gate's evidence.

0.2.0 is about **trusting the workbench**: 48 teaching labs checked against
independent references, vector signals with new viewers, printing, a
two-host engineering demonstration with failure and recovery scenarios, and
one execution path for Studio and headless nodes. It is still pre-MVP
software: APIs, file formats and protocols can change.

## Upgrading from 0.1.2

These changes can make an older diagram, deployment or plugin stop working:

- **Saved diagrams have no `diagram_version`.** Saved formats are not versioned
  before 1.0 and Studio keeps no compatibility code. `tools/update_diagrams.py`
  updates diagrams in place (without `--write` it lists the files that need it).
- **Rate-following elements reject `dt`, `sample_rate_hz` and sample counts.**
  Their parameters are physical (seconds, Hz); each element computes its step
  quantities for every run's rate. Older files must use the physical
  parameters; see [Signal Sources](SIGNAL_SOURCES.md).
- **Multi-rate graphs need one model time.** Every rate domain must be joined
  to the model-rate domain through Resamplers; validation names an element of
  each unjoined rate. Previously unjoined domains advanced one sample each per
  step.
- **Network boundaries are explicit.** Deployment no longer generates streams
  between nodes: a diagram's `streams` list and a direct wire between nodes
  are refused. Place `NetSink`/`NetSource` pairs (or the array/frame pairs)
  with Studio's **Insert Network Boundary**, `s7ctl insert-boundaries` or
  `tools/update_diagrams.py --s7ctl`; a saved stream keeps its id and
  settings.
- **Plugins must be rebuilt.** The plugin API is version 7 (0.1.2: 1), and the
  SDK's CMake packages accept only 0.2.x: use `find_package(s7core 0.2)`.
- **TLS clients trust only the configured S7 CA**, and a `wss://`
  `websocket.client.url` needs `websocket.client.node_uuid`; the server's
  certificate must name that node.

## Teaching laboratories

- **48 original MIT-aligned labs** in foundations (FN01–FN10), signal
  processing (SP01–SP16), control (CT01–CT14) and inference (IN01–IN08). Each
  has a saved diagram, a student guide with predictions, an independent
  reference test, a deliberate variation and a failure or limit case.
- All 48 are `studio-verified` on Linux: headless reference tests and the
  automated Studio open/run/observe/edit/save/rerun workflow pass, and the
  maintainer reviewed the [evidence](../education/EVIDENCE.md). They are frozen
  for 0.2.0.
- **File → Open Labs…** and **Help → Education: start here** open the lab
  index in Studio's offline help; clicking a diagram opens a working copy.
- Labs SP12, IN02, IN08 and SP16 use the optional s7spectral (and, for SP12,
  s7wavelet) analysis plugins, which the Linux package includes. A Studio
  build tree loads them at startup when they are built.

## Studio

- **Embedded node (ADR-030).** Studio runs diagrams on an embedded node built
  from the headless node's code instead of its own runtime. With a node
  certificate, "this Studio" can be a deployment node; Run of a placed diagram
  runs only the part placed on this Studio.
- **Vector signals.** Array-valued wires are drawn thicker and dark blue;
  connections are validated by element type and shape.
- **Waterfall** shows vector power spectra over time; the **Video Player**
  shows generated U8 grayscale and RGB frames.
- **Printing and PDF export** of diagrams (whole or chosen area, fit to page
  or tiled) and of Scope, phase, live, analysis, 3D, surface, Live Spectrum,
  Waterfall and Video Player views, on Linux.
- **Analysis viewers:** real and complex surfaces, impulse responses, STFT
  spectrograms and Morlet scalograms with CSV export; small completed captures
  are analyzed automatically.
- **Live Spectrum** observer (LED bars or curve, log or linear axis, I/Q
  support) and live mono/stereo audio spectrum examples.
- **Radio:** SDR device discovery, mono and stereo FM reception, and
  off-station tuning with a frequency shifter.
- **Instrument controls** open first in the parameter editor; **File → New
  Diagram**; the element library can be browsed by category or by providing
  library; mathematical block symbols.
- **Observation off the stepping thread:** recordings are lossless by
  default (the run waits and the log says how long); an opt-in mode drops
  samples instead and marks the recording incomplete. A viewer's failure no
  longer ends a run.
- Diagram files are treated as untrusted: port indices, probe ports and sheet
  sizes are checked.

## Elements

- **Filter design:** `Biquad` (RBJ cookbook and first-order kinds) and
  `AnalogPrototypeFilter` (Butterworth, Chebyshev I, Bessel; low/high/band-pass,
  band-stop, order 1–12), computed for each run's rate.
- **SDR:** `FrequencyShifter` and `ControlledFrequencyShifter` (complex NCO,
  exact 64-bit phase); hardware IQ capture as vector blocks.
- **Vectors:** `VectorAdd`, `VectorMultiply`, `VectorDelay`, `VectorFFT`,
  `VectorPSD`, `TestPatternFrame`, and `NetArraySink`/`NetArraySource` for
  arrays between nodes.
- **Models and estimation:** `Quantizer`, `SampleHold`, `StateSpace`,
  `KalmanFilter`; s7spectral adds `CrossCorrelation`, `ArgMax`, `Conv2D` and
  `FFT2D`.
- **Audio:** the `AudioEqualizer` schema element (5-band IIR, rate-following
  since 2.0.0).
- Backward Euler is a separate element with explicit startup and feedthrough.

## Runtime, numerics and distribution

- **Numbers in JSON are parsed correctly rounded everywhere**, so a local run
  and a deployment of the same file use identical parameters.
- Integrator fixes: trapezoid small-signal convergence, finite-area overflow,
  Gauss–Legendre Jacobian probes; coupled cones across nested-schema ports;
  per-domain trapezoid trials.
- **Retries:** a node reports when resuming after a fault cannot be exact
  (ADR-029); a retried step sends and receives one network value per committed
  step.
- **Two-host demonstration (G2):** a one-way 48 kHz audio equalizer chain
  across two nodes with independent references, resource metrics and four
  failure/recovery scenarios (`tools/run_g2_audio_demo.py`).
- **Python node (s7py):** static causal schedules, rate-following core
  elements, a separate data listener and `trusted_plaintext`; mixed C++/Python
  chain, fan-out, backpressure, restart and revision tests.
- **Transport hardening:** bounded handshakes, replay after a consumer
  restart, control message limits, atomic identity and peer files, element
  library size limit; SDR providers accept device-realized settings and report
  them.
- `s7runtime` names the option when `--step-rate` or `--serve-seconds` gets an
  invalid number.

## Artifacts

As in earlier releases, the general Linux build is a portable archive:

- **Linux x86-64:** `s7studio-0.2.0-rc1-linux-x86_64.tar.gz`, built on
  Fedora 45 with its notices from the moved tag (`3e28010`). It needs
  **GLIBC 2.44, GLIBCXX 3.4.36 and CXXABI 1.3.15**; older Linux distributions are not qualified. Extract the
  complete archive and start `s7studio`; `s7runtime`, `s7ctl` and the
  analysis plugins are in the same bundle. SHA-256
  `bedd6e5c85c1f6d41eab31fe8f78f4e6a4246edade8a633cdc925f7d9f263b6a`.
  The package and the extracted archive each passed 115 installed-package
  checks, read-only, in a clean Fedora 45 container without Qt or the source tree. The host provides
  the system OpenGL, ALSA, PipeWire and JACK libraries (`libOpenGL.so.0`,
  `libasound.so.2`, `libpipewire-0.3.so.0`, `libjack.so.0`) that desktop
  systems have.
- **Planned for 0.2.0, not built for this candidate:** Fedora 45 RPMs, Ubuntu
  26.04 DEBs and the Windows x86-64 ZIP (sound-only profile, Wine-qualified).

## Verified on this candidate

- Linux native suites: GUI 29/29 and non-GUI 212/212 on `332a170`, which
  include the headless and Studio tests of all 48 labs; on the final tag
  code (`1f84c0a`) again GUI 29/29 and non-GUI 215/215 (three new
  command-line tests).
- The two-host audio demonstration with node B on the Fedora 45 VM: shared
  and split-listener (120 s) runs and the four failure/recovery scenarios
  passed; output bit-identical to the one-process run
  ([results](G2_AUDIO_CHAIN.md#release-candidate-v020-rc1-2026-12-01)).
- The [distributed support matrix](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md) (D0)
  is frozen (maintainer, 2026-12-01).
- AddressSanitizer and UndefinedBehaviorSanitizer (GCC, leak detection on):
  all 161 tests without Studio pass with no finding. Studio is not built
  with sanitizers.
- Windows Release cross build under Wine: the first run, on `332a170`, found
  that Windows Release builds refused every feedback deployment ("causal_order
  must contain every flattened direct-feedthrough element exactly once"): an
  optimized `dynamic_cast` across Windows DLLs failed. Fixed in `538d5e0`,
  which the moved tag includes. On the final tag code (`1f84c0a`) the Wine
  suite passes 171 of 172 tests; the POSIX-only embedded-node test is skipped
  ([work plan](RELEASE_0.2.0_WORKPLAN.md)). Wine is not native Windows.
- Printing on paper: the maintainer printed diagrams and plots on a physical
  printer on Linux and found them correct (2026-12-01).
- Scalar performance passed on all four AV00 graphs with matching checksums.
  The largest increase in median time per step was 1.80% (`gain512`), within
  the 5% per-case limit. [Measurements and reproduction command](RELEASE_0.2.0_WORKPLAN.md#candidate-scalar-performance-gate)

## Still open before 0.2.0

- Build the Fedora RPM, Ubuntu DEB and Windows ZIP artifacts with checksums.

## Limits

Native Windows testing moved to 0.2.1; Windows results come from Wine, which
is not native Windows hardware testing. Windows printing is also 0.2.1.
Live cameras, video codecs, radio audio quality, a live two-host
microphone → equalizer → speakers round trip and further security work
(starting with SNI) are later releases. Observation storage is temporary rather than crash-durable;
save or export results explicitly.

## Change review scope

Written from the commit messages from `v0.1.2` to this candidate and the work
plan's gate records; changes later superseded by another commit are not listed
separately.
[Full comparison](https://github.com/alukin/s7/compare/v0.1.2...v0.2.0-rc1).
