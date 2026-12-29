# S7 product and release roadmap — 0.2.0 through 1.0.0

The [0.3.0 preview](RELEASE_0.3.0_NOTES.md) is published and its
qualification is complete for the documented preview scope.
The pinned 0.3.1 candidate passed local qualification. The
[regular release](RELEASE_0.3.1_NOTES.md) awaits qualification of the
final candidate and maintainer GO.

**Functional scope is frozen until 1.0.0.** Preserve the milestones below.
Defer new features outside this roadmap. The maintainer approved starting
0.4.0 compiler development on 2026-12-22. See the [SF09 GO decision](SCIENTIFIC_FOUNDATIONS_EVIDENCE.md#sf09-compiler-entry-assessment).

**Product vision:** S7 is a design and verification environment where the
saved diagram is the authoritative specification. S7's dynamic reference
runtime executes the design; a future native compiler produces efficient
software with equivalent observable causal/numerical semantics. Hardware
adapters bridge processing models to real sensors/outputs, independently
of the execution backend.

| Version | Purpose | Principal outcome | Status |
| --- | --- | --- | --- |
| **0.2.0** | **Verify and document** | Numerical/educational validation, useful two-host causal execution, reliable Studio, **mandatory array-valued local vector ports/wires, Waterfall and basic Video Player**, plus diagram/viewer printing (G4/P) to PDF and physical printers; reproducible packages | [Preview released December 2, 2026](RELEASE_0.2.0_NOTES.md) |
| **0.3.0** | **Bridge to reality** | 24 SDR labs, 12 audio labs, four video smoke tests, GStreamer audio/video, device pacing and deterministic capture/replay across provider/model/host boundaries | [Preview released December 18, 2026](RELEASE_0.3.0_NOTES.md). Preview qualification complete. |
| **0.3.1** | **Parameter sweeps and numerical correctness** | Studio/CLI parameter and sampling-rate sweeps, Gauss and trapezoid fixes, mandatory core-wide F128 capability with optional plugin support | [Pinned local candidate qualified](RELEASE_0.3.1_WORKPLAN.md#local-candidate-6b13af7) · [Release status](RELEASE_0.3.1_NOTES.md) |
| **0.4.0** | **Compile the model** | Local diagram -> validated/typed causal IR -> efficient C++ source and native executable; differential verification against S7 reference runtime | Preliminary |
| **0.5.0** | **Distributed coherence** | Explicit physical clock/coherence relationships, timing uncertainty, multi-domain signal processing and distributed sensing experiments | Preliminary |
| **0.6.0** | **Pre-GA integration beta** | Compile, build, deploy and run a real S7 DSP model on named ARM Linux hardware with microphone or SDR input | Preliminary |
| **1.0.0** | **General Availability** | Documented supported profiles, compatibility policy, reproducible artifacts and evidence-backed reliability/security/performance qualification | Future GA decision |

## Delivery milestones and acceptance ownership

**0.2.0 — Reliable engineering workbench.** The release includes 48 teaching
labs verified in Studio on Linux, a two-host audio equalizer demonstration,
local vector signals, Waterfall and Video Player viewers, and diagram and
viewer printing. The maintainer verified physical printing on Linux.
Windows evidence was collected under Wine.
[Release notes and verification results](RELEASE_0.2.0_NOTES.md)

**0.3.0 — Hardware-connected processing.** Development results cover
the 24 SDR and 12 audio labs, four video checks, GStreamer audio and
video, and device-paced capture/replay through the same saved models.
The [H0–H8 qualification record](RELEASE_0.3.0_WORKPLAN.md) documents
the maintainer's release decision, evidence and limits.

**0.3.1 — Parameter sweeps and numerical correctness.** Compare model
parameters and sample rates in Studio and the CLI. Core binary128 support
and the Gauss and trapezoid changes are reviewed in the
[numerical results index](NUMERICAL_RESULTS_INDEX.md).

**0.4.0 — S7 native compiler.** A supported local diagram is the
source specification; compile into optimized C++ and native binaries,
then independently compare numerical traces and state transitions
to the reference `NodeRuntime`. See
[compiler notes](RELEASE_0.4.0.md).

**0.5.0 — Distributed coherence.** Explicit physical time and clock
relationships, uncertainty, drifting streams and distributed
acoustic/SDR sensing experiments. Includes the calibrated SDR22 link
and shutdown tests, independent SDR23 RF capture and live reception,
and SDR24 measured two-radio timing.
[0.5.0 RF qualification](RELEASE_0.5.0.md#physical-rf-qualification)

**0.6.0 — Deployment beta.** Deploy compiled, verified DSP on at
least one real ARM Linux device, preferably Raspberry Pi with
microphones; separately qualify Linux LibreSDR/Zynq as a desired
additional profile. Measure memory, processing load, latency,
actual sample loss and recovery. See
[beta notes](RELEASE_0.6.0.md).

**1.0.0 — General Availability.** Only after supported-platform,
compatibility, documented limitations, reproducible release, stress,
security and reliability evidence supports an explicit GA decision.
Further pre-1.0 stabilization releases are allowed.

## Architectural dependencies

- **0.3.0** makes device interfaces trustworthy and independent of the
  current dynamic graph executor: provider owns I/O, causal model owns
  signal processing, host owns lifecycle/pacing/physical effects. Captured
  data can be replayed through the same model with independently checked
  outputs. No C++ source compiler is needed to pass 0.3.0.
- **0.4.0** makes the diagram executable without the general-purpose
  graph engine: an explicitly supported local model subset is compiled
  into readable, optimized C++. Generated code retains numerical and
  causal equivalence; physical device interfaces remain separate.
- **0.5.0** adds distributed coherence beyond nominal equal-rate clocks.
  Source-time provenance, drift, delay and uncertainty must be explicit.
  It need not compile a whole distributed graph into one executable.
- **0.6.0** integrates 0.3 hardware boundaries and 0.4 compiled models
  into a **real ARM Linux application**. Broad 0.5 coherence support is
  valuable but not a hidden prerequisite for a local physical target.
- **1.0.0** is contingent on explicit release qualification rather than
  dates or feature checklists alone. Further 0.x stabilization releases
  remain possible.

## 0.6.0 flagship acceptance demonstration

Use an actual saved S7 diagram, verify the model by replaying known
recorded inputs, generate native C++, build it for a named ARM Linux
target, deploy it without Studio or the general-purpose dynamic graph
loader, and process real microphone/SDR data via a qualified hardware
adapter. Compare retained captured input through the compiled model
and S7 reference execution. Record CPU, RAM, binary size, data rate,
latency/deadlines, queue occupancy, gaps, failure/restart and limitations.

**At least one physical ARM Linux profile is mandatory:** preferably
Raspberry Pi with qualified microphone hardware. A Linux LibreSDR
(Zynq-7020/ARMv7) with real IQ input is an important second target,
but requires separate driver, ABI and runtime qualification—compilation
for Raspberry Pi does not imply SDR device support. A second platform
may be added only with truthful evidence.

## Release naming

`v0.3.1` is designated a regular release. The project's pre-1.0
compatibility policy applies to APIs, saved formats and protocols.
The 0.6.0 ARM deployment beta may have interim `v0.6.0-beta.N` tags.
`v1.0.0` marks GA after the supported-platform, reproducible-build,
API/format, security, stability and documentation gates pass.

See the [0.2.0 work plan](RELEASE_0.2.0_WORKPLAN.md),
[printing contract](STUDIO_PRINTING_0.2.0.md),
[0.3.0 work plan](RELEASE_0.3.0_WORKPLAN.md),
[0.4.0 preliminary notes](RELEASE_0.4.0.md),
[0.5.0 preliminary notes](RELEASE_0.5.0.md), and
[0.6.0 preliminary notes](RELEASE_0.6.0.md).
