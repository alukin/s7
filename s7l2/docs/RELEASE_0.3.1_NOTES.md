# S7 0.3.1 release notes

**Regular release planned as `v0.3.1`. Publication is pending final
candidate qualification and maintainer GO.** The
[0.3.0 preview](https://github.com/alukin/s7/releases/tag/v0.3.0) is the
published download. These notes describe the 0.3.1 source and identify which
results apply to the pinned local candidate.

## Parameter and sampling-rate sweeps

Studio and `s7runtime simulate` can run a saved graph from fresh state for
each combination of element parameters and sampling rates. Use a common
duration in seconds to compare the same model interval, or use a fixed
step count in the CLI. Each run has its own constant rate, sample count and
time axis. Save `.s7sweep` results to reopen time traces, response curves
and surfaces in Studio. The CLI also writes CSV.

In Studio, add a parameter axis with **Sweep…** in Element Properties.
Open **Run → Run Sweep…** to set the duration and rate or enable a rate
axis. In the CLI use `--diagram-sweep` for saved axes, or supply
`--sweep` and `--rates`.
See [sweep runs and runnable examples](../examples/sweeps/README.md).

Source changes after the pinned candidate add copyable sweep errors in
Studio and opt-in sample alignment. **Snap off-grid element timings to
samples** in Studio and `--snap-timings` in the CLI adjust supported
timings for each run and record the adjustments. The same source adds
visual sweeps to selected labs and examples, including a component-value
sweep of RLC resonance and Q and a stepped-sine Bode measurement.
See the [RLC guide](../examples/frequency_response/README.md).

## Numerical precision

- F64 remains the default. Core real numerical paths support F128 and
  core complex paths support C128 where applicable. The registry review
  records 214 verified modes and five fixed-width roles. Plugins can
  opt into binary128 per element. Use a quoted decimal for a fractional
  parameter that needs its full binary128 precision in a diagram.
- Gauss–Legendre uses tighter F64 stage acceptance and gives
  element-and-stage diagnostics when the solve fails. All five measured
  nonlinear cases met their budgets, with more Newton work on those cases.
- Implicit trapezoid can accept a midpoint in a narrow rounding cycle
  after checking it against the original residual. The recovered 10 Hz
  pendulum still showed false rotations in the test.
- Typed sweep recordings keep F128 and C128 samples. Binary128 scalar
  recordings and replay through file elements also preserve their width.
  See [recording formats](RECORDING_FORMAT.md),
  [integrator choice](INTEGRATORS.md) and the
  [numerical results index](NUMERICAL_RESULTS_INDEX.md).

## Installation and upgrade

| Target | 0.3.1 candidate artifact |
| --- | --- |
| Fedora 45 x86-64 | RPMs for `s7`, `s7-studio` and `s7-devel` |
| Ubuntu 26.04 LTS amd64 | DEBs for `s7`, `s7-studio` and `s7-dev` |
| Linux x86-64 | `s7studio-0.3.1-linux-x86_64.tar.gz` |
| Windows 10 or later, x86-64 | `s7studio-0.3.1-windows-x86_64.zip` |

The [installation guide](INSTALL.md) gives package commands and
`SHA256SUMS` verification. Upgrade the runtime, Studio and installed SDK
as a matched version set. Install only `s7` for headless use. Build
out-of-tree plugins against the matching SDK. The plugin API version
remains 11, and the F64-only plugin test covers the explicit conversion
boundary. See the [plugin SDK guide](PLUGIN_INTERFACE.md).

## Verification and limits

- The pinned local candidate is `6b13af7aba3f798d11b26a69fc1f675282f840ef`.
  Its Fedora Studio build passed the 318 configured checks, including
  isolated tests and reruns. The Windows cross-build passed 229 of 230
  CTests under Wine, with one POSIX-only skip.
- Fedora and Ubuntu passed fresh, minimal and 0.3.0 upgrade installs.
  Relocated Linux and Windows bundles passed 115 and 21 checks
  respectively. The Windows bundle includes PortAudio sound and was
  tested under Wine. Native Windows desktop rendering and physical-device
  qualification are outside that evidence.
- The pinned package checksums and platform results apply to that candidate.
  Later source results, including the F64/F128 step tests and RC relay
  experiment, are recorded separately.
  [Candidate evidence](RELEASE_0.3.1_WORKPLAN.md#local-candidate-6b13af7) ·
  [Later numerical results](NUMERICAL_RESULTS_INDEX.md)

The [release contract](RELEASE_0.3.1.md) gives the mandatory gates and
decision. [0.3.0 release notes](RELEASE_0.3.0_NOTES.md) cover the hardware,
media and teaching workflows carried into this release.
