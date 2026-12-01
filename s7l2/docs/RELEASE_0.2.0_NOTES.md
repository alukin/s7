# S7 0.2.0 — release candidate 1

**Draft for `v0.2.0-rc1`.** This candidate is the source the 0.2.0 release
gates are now run against. It is not a release: the qualification listed
under [Still open](#still-open-before-020) must pass on this source before
0.2.0 is tagged. The [release contract](RELEASE_0.2.0.md) defines the
scope and the [work plan](RELEASE_0.2.0_WORKPLAN.md) records each gate's
evidence. These notes summarize the gates; they are not yet a reviewed
account of every change since `v0.1.2`.

## What 0.2.0 adds

- **Teaching laboratories.** 48 original MIT-aligned labs (foundations,
  signal processing, control, inference) with a saved diagram, a student
  guide, an independent reference test, a variation and a failure case each.
  All 48 are `studio-verified` on Linux and frozen for 0.2.0; see the
  [course map](../education/COURSE_MAP.md). SP12, IN02, IN08 and SP16 need the
  optional s7spectral (and, for SP12, s7wavelet) analysis plugins, which the
  portable Linux package includes.
- **Vector signals.** Rank-1 array ports and wires in Studio and the runtime,
  with zero-copy local fan-out, `VectorAdd`, `VectorMultiply`, `VectorDelay`,
  `VectorFFT`, `VectorPSD` and `NetArraySink`/`NetArraySource`.
- **Observers.** A Waterfall view of vector spectra and a basic Video Player
  for generated U8 grayscale/RGB frames (`TestPatternFrame`).
- **Printing.** Diagrams and supported viewers print to PDF and to printers
  on Linux, with fit-to-page and tiling.
- **Filter design and SDR elements.** `Biquad` and `AnalogPrototypeFilter`
  (Butterworth, Chebyshev I, Bessel); `FrequencyShifter` and
  `ControlledFrequencyShifter`.
- **Embedded node.** Studio runs diagrams on an embedded S7 node
  (ADR-030) instead of its own runtime path.
- **Explicit network boundaries.** Cross-node streams are explicit `Net*`
  elements in the diagram; S7 no longer generates hidden streams.
- **Distributed work.** A two-node 48 kHz audio equalizer demonstration with
  independent references and four failure/recovery scenarios; Python node
  data-profile parity (separate data listener, `trusted_plaintext`, schedule
  v1); multi-node chain, fan-out, backpressure, restart and revision tests
  across C++ and Python; an authorization and failure negative matrix.
- **Runtime command line.** `s7runtime` rejects invalid numbers for
  `--step-rate` and `--serve-seconds` and names the option.

## Still open before 0.2.0

- Freeze the [distributed support matrix](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md)
  (D0) and set the scalar performance threshold for vector-signal work.
- Rerun the release gates on this candidate: Linux non-GUI and GUI suites,
  sanitizers, the Wine suite of the Windows cross build, the 48 labs, and the
  two-host audio demonstration on the development host and the VM (G2
  timing has not been requalified since the explicit-boundary change).
- Build the Linux portable, Fedora RPM, Ubuntu DEB and Windows ZIP artifacts
  from this source with notices, hashes and installed-package checks.
- Print on a physical printer.

## Limits

Native Windows testing moved to 0.2.1; Windows results come from Wine, which
is not native Windows hardware testing. Windows printing is also 0.2.1.
Live cameras, video codecs, radio audio quality and further security work
(starting with SNI) are later releases. This is pre-MVP software: APIs, file
formats and protocols can change.
