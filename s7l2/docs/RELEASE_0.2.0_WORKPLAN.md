# S7 0.2.0 work plan — qualification and remaining delivery

**Scope revised 2026-11-18; printing added on 2026-11-20; local vector ports/wires, Waterfall and a basic Video Player added as mandatory 0.2.0 targets by the maintainer on 2026-11-23. Implemented by 2026-11-28; final-candidate qualification remains open (status refreshed 2026-11-30).** The [release contract](RELEASE_0.2.0.md)
supersedes older feature assignments. The primary acceptance example is a
**useful two-host engineering workflow** — source, processing/model,
independent numeric validation and observation — not a cross-host feedback
stress test. Feedback loops remain automatic scheduler regressions; physical
cross-host feedback is optional. The source still identifies as 0.1.2 and
previous experiments are not final candidate qualification.
The maintainer also approved an MIT-aligned education workstream:
[48 proposed exercises](../education/COURSE_MAP.md), with
[24 named 0.2.0 core labs](../education/IMPLEMENTATION_PLAN.md)
to be independently qualified, not counted as completed by declaration.

This file is the **single live status and acceptance record** for 0.2.0.
Keep detailed algorithm derivations, research data, architectural discussions
and historical implementation plans in their existing documents and Git
history. Do not duplicate them here or silently convert experiments into
production guarantees.

**Education delivery update, 2026-11-19:** the maintainer requested new
purpose-built diagrams rather than reuse of older examples. The
[core manifest](../education/CORE_MANIFEST.md) audits the 24 core targets and
records FN01–FN06, CT01–CT08, SP01/SP03, SP05–SP11 and SP14 (24 developed core labs). Their
[development evidence](../education/EVIDENCE.md)
does not close an educational or release gate.

## Status and acceptance matrix

Definitions: **Implemented** means code is present, not release-qualified;
**Evidence delivered** means bounded research/test artifacts are available;
**Partial** means some but not all acceptance cases are recorded;
**Open** means an acceptance decision, implementation, fix or test remains;
**Deferred** means explicitly excluded from 0.2.0. Historical passing tests
must not be reported as final-candidate tests.

| Item / release gate | Status at scope revision | Existing evidence | Required remaining acceptance | Lead |
| --- | --- | --- | --- | --- |
| **G1 — Local numerical and semantic regressions** | Implemented baseline; final gate open | [Numerical matrix](NUMERICAL_VALIDATION_MATRIX.md), [integrator review](INTEGRATOR_REVIEW_2026-11-17.md), [0.1.2 notes](RELEASE_0.1.2_NOTES.md) | Complete final-candidate numerical/causality/type/rate/rollback/reference tests, including supported coupled methods; preserve recorded envelopes | Maintainer/Codex |
| **G1/V — Local vector-valued signal ports and wires** | **Implemented; final-candidate qualification open.** AV00–AV18 merged 2026-11-27 (PR #27, #28; AV18 checkpoint on `839c06b`); vector wires in Studio, `VectorAdd`/`VectorMultiply`/`VectorDelay` and `NetArraySink`/`NetArraySource` added 2026-11-28/29. The [candidate scalar performance gate](#candidate-scalar-performance-gate) passed. Sanitizer evidence for retained leases (development runs 2026-11-30, GCC ASan+UBSan, no Studio in that tree: the 14 array/vector/lease tests and 152 of the 157 non-Studio tests pass on `fa83d9c` sources; the other 5, the out-of-tree SDK plugin tests, pass after `f02ae2c`; **on the release candidate (2026-12-01, `14fc8e6`, code identical to `v0.2.0-rc1`): all 161 non-Studio tests pass under GCC ASan+UBSan with leak detection, no sanitizer finding**) | [Array/zero-copy architecture](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md), AV00 scalar baseline and independent FFT/convolution implementations | Rank-1 typed array ports/wires, minimal rank-2/3 U8 frame values, CPU bounded leases, typed shape validation, zero-payload-copy local fan-out, compiled binding, commit/rollback, nested-schema and scalar regression; deterministic saved diagrams and negative tests | Maintainer/Codex |
| **G1 / EDU — MIT-aligned teaching laboratories** | **All 24 named core labs developed with development evidence (2026-11-19/20)**; the 24 later labs (FN07–FN10, SP02/04/12/13/15/16, IN01–IN08, CT09–CT14) developed 2026-11-30 and **added to the 0.2.0 scope by the maintainer on 2026-11-30**; **maintainer accepted the evidence of all 48 on 2026-12-01: `studio-verified` on Linux and frozen for 0.2.0** ([review record](../education/EVIDENCE.md#maintainer-review-and-freeze-2026-12-01)); release-candidate rerun and installed-package checks open (CT04/CT05/CT08 re-laid out 2026-11-28). Native Windows moved to 0.2.1 | [course map](../education/COURSE_MAP.md), [existing examples](../examples/README.md), [lab standard](../education/LAB_STANDARD.md) | Create new educational diagrams using older examples only as references; qualify the agreed 24 named core labs with independent oracles, failure/limitation cases, source attribution, Studio workflows and release-package checks; list blocked cases explicitly | Maintainer/Codex |
| **G4/F — Filter design elements** | **Approved 0.2.0 scope amendment (maintainer, 2026-11-29); implemented and tested 2026-11-29** | [Filter design elements](FILTER_DESIGN_ELEMENTS.md) | `Biquad` and `AnalogPrototypeFilter` (Butterworth, Chebyshev I, Bessel; low/high/band-pass, band-stop), rate-following, independent analytic and SciPy-fixture references, Studio example and docs | Maintainer/Codex |
| **G4/S — SDR frequency shifter** | **Implemented 2026-11-29** (elements, tests, offline example, `fm_receiver` offset tuning); audio-quality comparison on the radio moved to 0.3.0 (maintainer, 2026-11-29) | [Frequency shifter plan](FREQUENCY_SHIFTER.md) | `FrequencyShifter` (parameter) and `ControlledFrequencyShifter` (signal input): complex NCO mixers, rate-following, exact 64-bit phase; offline two-station channel-selection example and test, `fm_receiver` offset tuning with an opt-in live check | Maintainer/Codex |
| **G2 — Practical two-host engineering workflow** | **Demo implemented and qualified on 2026-11-28 locally and across the development host and an Oracle Linux 10 VM; correctness requalified with equalizer 2.0.0 on 2026-11-29** ([G2 audio chain](G2_AUDIO_CHAIN.md#4-qualification-run-2026-11-28)). The maintainer decided on 2026-11-29 that the development host plus the VM is sufficient; no run on two physical hosts is required. **Release candidate `v0.2.0-rc1` passed on 2026-12-01 with node B on the Fedora 45 VM** (maintainer: not the Oracle Linux VM): shared and 120 s split-listener runs, bit-identical to the one-process run, and the four failure scenarios ([RC results](G2_AUDIO_CHAIN.md#release-candidate-v020-rc1-2026-12-01)); VM clock offset 11–13 ms and node B stalls up to 2.5 s recorded, no loss; **correctness requalified again on 2026-11-30** after explicit boundaries and ADR-030 (revision `fd342b0`, [results](G2_AUDIO_RESULTS_2026-11-30.json)); timing not requalified, 120 s split-listener run not repeated | [ADR-027](../../doc/S7_Architectural_Decisions.md#adr-027), [schedule contract](DISTRIBUTED_CAUSAL_SCHEDULE.md), [Phase 4](CROSS_NODE_CAUSALITY_PHASE4.md) | Two hosts (the development host and the Oracle Linux 10 VM suffice), useful deterministic input → processing → recorded/observed output, independent reference and resource metrics; separate multiprocess feedback/invalid-cycle regressions | Maintainer/Codex, coordinated with teren_ukr |
| **G3 / D0 — Common distributed contract and test matrix** | **Frozen by the maintainer on 2026-12-01** (drafted 2026-11-29): [support matrix](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md); cross-language checks in ctest and the CI dependencies; covers explicit network boundaries (section 7); second host for C++ runs: the Fedora 45 VM | C++/Python existing control and F64 data streams; shared fixtures; [transport lab](../../s7py/tools/transport_lab/README.md) | Freeze supported topology, security/transport profiles, host and resource envelopes; record expected pass/fail matrix; make cross-language checks required CI | Maintainer (reassigned 2026-11-29: teren_ukr unavailable) |
| **G3 / D1 — Python data-profile parity** | **Implemented 2026-11-29:** s7py separate data listener and `trusted_plaintext`, schedule v1, rate model; 12-combination two-node matrix passes; rerun after the explicit-boundary migration (2026-11-29) | Python F64 mTLS graph streams, ACK/RESUME and fault handling | Explicit split data listener and trusted-plaintext policy plus negative cases with C++; no implied Python cross-node static-feedback scheduling | Maintainer (reassigned 2026-11-29: teren_ukr unavailable) |
| **G3 / D2 — Multi-node lifecycle** | **Covered 2026-11-29:** chain, fan-out, backpressure, overflow with recovery (protocol amended: a recovered consumer RESUMEs), restart/redeploy/recover and revisions across C++/s7py ([support matrix](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md)) | Local mixed-language chain and reconnect checks | Headless forward chain, fan-out, slow consumers, gaps, restart/redeploy/reconnect, controlled recovery and revisions; no obligatory multi-host feedback loop | Maintainer (reassigned 2026-11-29: teren_ukr unavailable) |
| **G3 — Failure and authorization boundary** | **Covered for 0.2.0 (2026-11-30):** negative matrix (identity, policy, plaintext fallback, listener misuse, loops, missing schedule; authorization and pinned Studio in C++ and s7py, 2026-11-30); a retried step keeps one network value per committed step (ADR-029 amendment, 2026-11-30); G2 failure/recovery scenarios with operator steps; RESUME recovery amendment; transport hardening; operator recovery in one place ([OPERATOR_RECOVERY.md](OPERATOR_RECOVERY.md), 2026-11-30); [security items](SECURITY_TODO.md) rechecked and fixed (2026-11-30); further security work, starting with SNI, is [0.3.0](RELEASE_0.3.0.md#security-work-after-020-maintainer-2026-11-30) (maintainer, 2026-11-30). Wire protocol 12.1 item 1 rewritten for explicit boundaries; the four failure scenarios passed across the host and the VM ([results](G2_FAILURE_RESULTS_2026-11-30.json)) (2026-11-30). Remaining: a rerun on the release candidate | Existing [wire/stream contract](../../doc/S7_Network_Wire_Protocol_v1.md), control authorization and [schedule limits](DISTRIBUTED_CAUSAL_SCHEDULE.md) | Assert unauthorized, wrong-pin, profile mismatch, missing values, non-atomic network sends and explicit faults; document limits and operator recovery | Maintainer/Codex + teren_ukr |
| **G4 — Studio and packaged candidate** | **Tooling present; final gate open.** Feature-branch checkpoint 2026-11-27 (Linux non-GUI, 17 GUI suites, Wine relocated bundle). Studio runs on an embedded node (ADR-030, 2026-11-29/30). Open: candidate build, native Linux packages rebuilt and relocated, notices, hashes, full GUI and Wine suites after ADR-030 (development runs 2026-11-30 on `44789b8`: Linux GUI 29/29 and non-GUI 212/212; Wine 167/169 (Debug cross build `build-win`), the POSIX-only embedded-node test skipped and `s7transport_beast_stream_smoke` failing once under heavy host load, 6/6 on a quiet host, after fixing eight Wine test-harness failures; portable package rehearsal without notices, which need the RPM host: 115 relocated checks, 48 labs, plugin labs stepped). **0.2.0-rc1 Linux portable package (2026-12-01):** built from the RC1 sources on Fedora 45 with notices; 115/115 installed-package checks pass read-only in a clean `fedora:45` container without Qt or sources ([notes](../tools/linux/NOTES.md)); the build found and fixed two RC defects (SDK consumers requested 0.1, the glibc scan could end `package.sh` silently). Linux portable tarball `s7studio-0.2.0-rc1-linux-x86_64.tar.gz` made with `tools/release/make_release.sh` on Fedora 45 (SHA-256 in its `SHA256SUMS` and the [RC notes](RELEASE_0.2.0_NOTES.md#artifacts)); the extracted archive passed the same 115 checks. **Wine on the release candidate (2026-12-01, Release cross build `build-win-release`, Clang 22):** the first run failed 4 tests (`s7net_causal_schedule_smoke`, `s7_two_node_deployment`, `s7_two_node_split_mtls`, `s7_two_node_split_trusted_plaintext`): optimized cross-DLL `dynamic_cast` to the `final` `SchemaPort` failed, so every feedback deployment was refused on Windows Release builds (not on Debug or Linux). Fixed in `538d5e0` (the `v0.2.0-rc1` tag was then moved from `332a170` to include it; the Linux code is unchanged) by making `-fno-assume-unique-vtables` a public s7core option on Windows Clang ([Windows build](WINDOWS_BUILD.md)); then 168/169 with the POSIX-only embedded-node test skipped, in 2 of 3 full runs; the third had `s7studio_document_session` killed after 0.8 s (cause not found; it passed 5/5 alone and in both other runs). **On the moved `v0.2.0-rc1` tag (`402046c`, 2026-12-01):** 168/169 pass, the POSIX-only embedded-node test skipped, no failure. **The tag moved again the same day for two Studio fixes (`e63e4c9` command-line help, `1f84c0a` Bode redisplay); on that code Linux GUI 29/29, non-GUI 215/215 and Wine 171/172 (POSIX-only test skipped).** The Linux portable package and archive were rebuilt from the final tag (`3e28010`) on Fedora 45 the same day: 115/115 installed-package checks each for the package and the extracted archive in the clean `fedora:45` container; new archive SHA-256 in the [RC notes](RELEASE_0.2.0_NOTES.md#artifacts) (the earlier archive from `332a170` is superseded). Wine is not native Windows. Open: RPM/DEB and Windows artifacts and their checksums | [Studio testing](STUDIO_GUI_TESTING.md), [Linux packages](NATIVE_LINUX_PACKAGES.md), [Windows checks](WINDOWS_BUILD.md) | Complete configured Linux/Studio/Wine regressions; candidate artifact rebuilding, relocation, notices, hashes and accurate native-vs-Wine qualification. Native Windows builds and Windows printing moved to the 0.2.1 update release (maintainer, 2026-11-29) | Maintainer/Codex |
| **G4/W — Waterfall observer** | **Implemented; final-candidate qualification open** (AV10–AV15, `VectorFFT`/`VectorPSD` with a DFT oracle, `examples/time_frequency/waterfall_psd.s7diagram`, PDF checks on Linux and Wine in the AV18 checkpoint) | [Array/zero-copy architecture](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md), existing Studio spectral analysis | Whole 1D FFT/PSD array values from deterministic IQ reference -> independent read-only time-frequency waterfall, axes/window/normalization, bounded history, discontinuity, saved diagram, visual regression and package check; no required live radio | Maintainer/Codex |
| **G4/V — Basic Video Player observer** | **Implemented; final-candidate qualification open** (`TestPatternFrame` U8 gray/RGB, `examples/video/video_patterns.s7diagram`, optional MJPEG record/replay plugin; RGB pixel and PDF checks in the AV18 checkpoint) | [Array/zero-copy architecture](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md), video experiment notes | Generated/recorded U8 grayscale/RGB whole frames via actual local S7 array ports -> play/pause presentation, fit, frame/format status, bounded presentation skipping, image/pixel oracle, diagram reopen and package verification; no camera/codec provider required | Maintainer/Codex |
| **G4/P — Studio diagram/viewer printing** | **P01–P09 implemented on Linux (2026-11-28) with automated PDF checks; qualification open** (candidate run, installed package). **Physical printer: the maintainer printed diagrams and plots on Linux on 2026-12-01 and found them correct.** Windows printing moved to 0.2.1 | [Printing contract](STUDIO_PRINTING_0.2.0.md), existing Studio viewer architecture | Diagram and supported viewer output PDF/printer paths; correct page scale, labels, snapshot, error/cancel, package and supported-platform evidence | Maintainer/Codex |
| **G4 — Reproducible engineering demonstration** | **Implemented 2026-11-29:** the G2 two-node equalizer (public diagram, independent references, headless setup, recordings, resource metrics) with four failure/recovery scenarios (`run_g2_audio_demo.py failure`, ctest `s7_g2_failure_*`); passed on the release candidate `v0.2.0-rc1` with node B on the Fedora 45 VM (2026-12-01); correctness requalified 2026-11-30 | [G2 audio chain](G2_AUDIO_CHAIN.md#5-failure-and-recovery-2026-11-29), [distributed schedule smoke cases](DISTRIBUTED_CAUSAL_SCHEDULE.md) | Public practical diagram, independent reference, headless setup, observation/recording workflow, resource metrics and failure/recovery results | Maintainer/Codex |

**The three new 0.2.0 items above are explicit maintainer-approved scope amendments.** They do not require the complete array-processing roadmap, live camera, video codecs or new remote tensor-wire protocols; follow [the bounded slice](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md#5-mandatory-020-minimal-vertical-slice-new-scope).

**Not on the 0.2.0 critical path:** D3 runtime administration and restart
protocol, D4 full credential tooling and remote provisioning UX,
U3 signal generator, U4 certificate viewer, U5 Trusted Networks UI, video
providers V0–V5, general test-label taxonomy T1, within-node parallelism,
automatic coherence/hardware clock alignment and multi-rate distributed
scheduling. Their previous detailed requirements remain in Git history and
linked design documents; the [0.3.0 record](RELEASE_0.3.0.md) is a candidate
backlog, not an automatic commitment to deliver everything in that release.

## Ownership and coordination

- **Maintainer/Codex:** S7 formal semantics, local numerical regressions,
  educational lab development and verification, compiled causal schedule,
  the two-host engineering example, Studio and
  final packaging/release decision. Preserve serial execution and the
  existing production numerical contracts.
- **2026-11-29:** teren_ukr is unavailable, so the maintainer took over D0–D2
  so that 0.2.0 does not wait.
- **teren_ukr (until 2026-11-29):** D0 common-subset definition, D1 Python split-profile parity
  and D2 multi-node lifecycle. Own the corresponding cross-language
  fixtures and required checks. Coordinate network/control contract
  changes with the maintainer before implementations diverge.
- **Shared boundary:** C++ remains the reference for execution semantics;
  Python conformance covers an explicitly named subset. Do not make
  Python support for every C++ feature a hidden acceptance criterion.
  Ownership can change by an explicit maintainer decision, not by an
  unnoticed work-plan edit.

No separate workstream may introduce distributed graph semantics based on
packet arrival time. Control identity and authorization remain verified at
the transport and control boundary. Studio is a client of headless services,
not a second simulation/control implementation.

## Remaining work, in dependency order

### New array-valued signals and viewers — mandatory narrow slice (G1/V, G4/W, G4/V)

Follow [array signals and zero-copy design](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md), the source-based impact inventory and the Codex work plan, not an unrelated frame/media runtime. **Preserve existing scalar element implementations; add new vector elements.** The revised Codex plan divides AV00–AV18 into **individually bounded unsplit or suffixed AVxxa/b/c/d sessions**, each at most five hours including verification and handoff, with mandatory further split if too large; it is not evidence that any gate has passed.

1. Implement local array-valued port descriptors, fixed shapes and CPU lease-backed zero-copy connections while preserving scalar native storage, existing numeric SignalType IDs, causal direct-feedthrough and causal-memory **per-rate-domain** publication/rollback (ADR-021/022); reject unsupported implicit/coupled numerical array trials and standalone array Schema::step(), while supporting flattened nested ports.
2. Provide deterministic array source/pass-through, whole-array VectorDelay, and a frame-valued FFT/PSD path with independent complex-IQ numerical oracle. Verify bounded buffers, fan-out identity, lifetime, shape/type mismatch, forced faults, scalar regression and exact saved-diagram headless execution. Do not rely solely on the existing scalar peak-only FFT plugin.
3. Implement the read-only Waterfall viewer with spectrum-row ordering, frequency/time axes, selectable range and bounded history; independently compare bins and selected display pixels, including gaps and lifecycle changes.
4. Implement the basic Video Player viewer for generated/recorded grayscale and RGB U8 whole frames delivered through S7 array ports. Include presentation-only pause/resume, fit, frame metadata, dropped presentation counters, save/reopen and explicit unsupported-format paths. Camera, decoding, FFmpeg and GStreamer are not 0.2.0 prerequisites.
5. Verify both viewers under G4/P **P08/P09** print/PDF and packaging, with coherent retained snapshots and independent image checks; the **separate P01–P07 printing implementation and qualification remains mandatory**, not hidden in AV17. Record actual source SHA, platform, results and exclusions; a nonblank image is not sufficient acceptance.

**Exit:** G1/V, G4/W and G4/V have tested concrete diagrams, independent references and complete Studio/print/package acceptance, all on the same final candidate as G1–G4. Implemented 2026-11-23..29 (see the matrix); the final-candidate acceptance remains.



### Review-driven architecture blockers and parallel execution branches

**Status:** D1 compatibility policy, D2 publication, D3 buffer ownership and D4 descriptor foundation, D6 provenance semantics and D7 nested array scope accepted. D5 FFT and PSD conventions accepted. Release qualification remains open. See the independent review, [design decision register](ARRAY_SIGNALS_ZERO_COPY_DESIGN.md#open-decision-register--explicit-maintainer-approval-required) and AV dependencies.

1. **Before invasive work:** AV00 records source SHA, scalar benchmarks, the installed SDK and rebuilt repository plugins, and ADR-021/022/024/029 behavior. Accepted D4 defines the AV01 shape/layout foundation. Accepted D3 defines producer reserves and optional retention. Resolve D2 publication before compiled commit work. D7 sets the standalone Schema boundary. D5 FFT/PSD and D6 provenance gate their dependent features.
2. **Shared runtime foundation:** AV01 -> AV02/AV03 and AV04 may proceed independently after prerequisites; AV05a/b compile slot binding, AV06a/b perform per-domain commit and fault/retained-lease tests. **No public array element before AV06b**. AV07a/b provides whole-array memory, AV08a/b supports **flattened** schema aliases and persistence; AV09a is an earlier *internal* fixture, AV09b public new scalar-preserving vector elements.
3. **Independent viewer branches:** after core safety, AV10a/b (reused FFT backend) -> AV11a/b PSD -> AV15a/b Waterfall; separately AV12 U8 deterministic whole frames -> AV16a/b Video Player. Both use AV13a/b bounded **committed-array** observation and AV14a/b Studio descriptor-aware **observer+ordinary** wiring/registry. **AV12 does not depend on AV15** and a Video Player need not wait for Waterfall.
4. **Observer and rate boundaries:** optional viewer retention has separate execution reserve and bounded drop/cancellation accounting. A whole C32[N] is one causal step, not N sample ticks. Rational graph-domain rate does not imply physical sample rate, sample index, frame identity or PTS. Metadata absence, gaps and propagation must be explicit; scalar Resampler is not an in-block converter. Per-domain output rollback does not undo earlier committed domains, private state or physical I/O.
5. **Printing and qualification:** AV17a/b owns **P08/P09** coherent viewer snapshots, help, packaging and installed SDK evidence; **P01–P07 remains an independent G4/P workstream**. AV18a/b/c/d independently qualify candidate-specific headless/numerical, memory/performance, Studio/complete P01–P09 and SDK/packages. AV completion alone does not close existing G1 numerical/EDU, G2 two-host, G3 lifecycle, G4 packages/printing gates. All evidence uses **one candidate SHA** or records explicit exclusions and approval.

**Required release evidence additions:** shape/rank/stride/overflow and array-trial negatives, zero-copy identity and copy ledger, direct and memory faults and multi-rate retry, tiny-pool producer progress and cancellation, retained lease lifetime and sanitizers, independent FFT/PSD/frequency-axis oracles, U8 grayscale/RGB pixel oracles including padded rows if supported, actual UI image and PDF-page review, baseline and candidate scalar timing and allocations, and repository plugins rebuilt against the installed SDK.

### AV18 feature-branch qualification checkpoint

Tested source `839c06be0f917dead74f5085fccd51b931af93ef` on Fedora 45 with GCC 16.2.1 and Qt 6.11.2. This records evidence for the feature branch. Repeat the release gates on the merged candidate.

| Check | Result |
| --- | --- |
| Linux Release CTest outside the `gui` label | 153/153 passed after rebuilding `build-tests`. This includes all five previously failing Studio checks, the saved array graphs and the installed spectral SDK smoke. GUI processes used `QT_QPA_PLATFORM=offscreen`. |
| Linux Studio GUI on private Xvfb | All 17 GUI suites outside the four bundled-example shards passed across the initial run and retries. The LTI test initially overlapped relinking of its executable. The aggregate workflows passed a standalone rerun in 231 seconds. |
| Array forwarding and storage | The Linux array fixture passed 20,000 warm steps without counted C++ allocations on the stepping thread or payload materialization by forwarding. Pool, observer retention, direct and memory rollback and nested schema tests passed in the same suite. |
| P08/P09 on Linux | The saved array viewers and MJPEG replay generated PDFs on a private Xvfb display. Poppler verified the Waterfall gap stripe, RGB marker and replay presentation timestamp. The cancellation and failed-destination checks passed. |
| Optional FFmpeg plugin on Linux | 3/3 standalone tests passed in Release and 3/3 under ASan/UBSan, including record/replay and truncated-file handling. |
| Relocated Windows Studio under Wine | Cross-build and packaging passed. The bundle included Qt PrintSupport and both array viewer examples. All 21 package smoke checks passed on retry with Wine 11.21 and Windows Qt 6.12.0. The bundled startup, Scope Run, Phase Portrait, Phase Trajectory 3D, and Live Spectrum also passed individually. The Waterfall and grayscale/RGB fixtures exported PDFs, with the rendered gap stripe and RGB pixels verified by Poppler. Native Windows and the optional FFmpeg plugin remain outside this run. |

The Release scalar benchmark alternated this build and a fresh AV00 baseline (`65d4d366bddba4c941719c8f7821e19d0e3f999c`) on logical CPU 4. Each result is the median of five one-million-step measurements. Checksums matched in all four cases.

| Scalar benchmark | AV00 median (ns/step) | Feature branch median (ns/step) | Change |
| --- | ---: | ---: | ---: |
| `gain512` | 1785.25 | 1790.42 | +0.29% |
| `wide512` | 1444.25 | 1458.83 | +1.01% |
| `feedback` | 28.61 | 29.80 | +4.16% |
| `nested_feedback` | 208.18 | 208.48 | +0.15% |

Run these measurements with `taskset -c 4 <build>/s7core/s7core_indexed_benchmark <case> 1000000` for both builds.

### Candidate scalar performance gate

**Passed on 2026-12-02.** For 0.2.0, each AV00 scalar case must have identical
output checksums across all runs and a candidate median time per step at most
1.05 times its baseline median. The 5% per-case limit was set before this run.

Both builds ran on logical CPU 4 of the same AMD Ryzen 7 4700U under Linux
with GCC 16.2.1 in Release mode. AV00 was `65d4d366`. The candidate was
`2f4e5fc`, which differs from the published RC1 tag commit `3e28010` only
in release documentation. The benchmark source was identical. Each median
uses five process runs of one million steps, alternating which build ran
first. All four checksums matched their respective baselines.

| Case | AV00 (ns/step) | RC1 (ns/step) | Change |
| --- | ---: | ---: | ---: |
| `gain512` | 1765.81 | 1797.55 | +1.80% |
| `wide512` | 1429.37 | 1441.75 | +0.87% |
| `feedback` | 28.7785 | 28.6099 | -0.59% |
| `nested_feedback` | 206.028 | 206.516 | +0.24% |

To reproduce from the project root with the two Release benchmark executables:

```bash
taskset -c 4 python3 s7core/benchmarks/compare_indexed.py \
  "$av00_build/s7core/s7core_indexed_benchmark" "$rc_build/s7core/s7core_indexed_benchmark" \
  --cases gain512,wide512,feedback,nested_feedback --steps 1000000 --repeats 5
```

P01–P09 are implemented on Linux (2026-11-28) and still require qualification. The diagram, recorded Scope, phase views, live oscilloscope, Surface, Response and Time-Frequency need PDF and printer actions. Physical-paper inspection remains an opt-in manual check. [Printing contract](STUDIO_PRINTING_0.2.0.md)

### Education phase — prepare and qualify the curriculum

The [education implementation plan](../education/IMPLEMENTATION_PLAN.md)
owns the detailed Codex handoff. The education track may progress in
parallel with the D0–D2 distributed workstream:

1. Audit the actual diagrams, generators and tests as implementation
   references. Per the maintainer's 2026-11-19 decision, create new
   purpose-built educational diagrams in `education/labs/`; do not
   deliver the older examples as labs. Track gaps in the
   [core manifest](../education/CORE_MANIFEST.md).
2. Verify primary-source topic alignment and any exact book references;
   write original S7 exercises, not copied MIT problems/answer keys.
3. Implement the **FN01–FN06, SP01/SP03/SP05–SP11/SP14 and
   CT01–CT08** core in reviewable lab-family PRs. Each requires
   an independent numeric oracle, tested saved diagram, clear
   initial-state/sample conventions, and one meaningful negative case.
4. Verify Studio open → run → observe → edit → rerun and installed
   package access; record which checks were automated or genuinely
   performed interactively. Preserve headless-runtime semantics.
5. Once locally verified, reuse SP06 as the preferred G2 two-host
   signal-processing demonstration if its supported transport and
   recorded-output path qualify.
6. Maintain an evidence-backed lab-status matrix, including exact
   candidate SHA, reference/test paths, commands, platform, rate
   envelope and blocked reasons. Change the named core only after
   explicit maintainer approval.

7. The 24 later labs (in scope since the maintainer's 2026-11-30 decision)
   follow steps 2, 4 and 6 to the same standard; record their development
   evidence in [EVIDENCE.md](../education/EVIDENCE.md).
8. **Done 2026-12-01:** the maintainer accepted the evidence of all 48 labs;
   they are `studio-verified` on Linux and their content is frozen for 0.2.0.
   Remaining: rerun on the release candidate and the installed-package checks.

**Exit:** agreed educational core and the later labs meet
[LAB_STANDARD.md](../education/LAB_STANDARD.md), with actual
test and Studio/package evidence on the release candidate.

### Step 1 — Freeze D0 and the candidate qualification matrix

**Done 2026-12-01:** the maintainer froze the [D0 support matrix](DISTRIBUTED_SUPPORT_MATRIX_0.2.0.md)
for 0.2.0. Item 2's physical second host was replaced by a VM (maintainer,
2026-11-29); the Fedora 45 VM from the release candidate on (2026-12-01).

1. Inventory existing C++, Python and Java implementation subsets. Document
   which operations and data profiles are **supported**, **supported after a
   listed D1 task**, or **not part of this release**.
2. Specify the test hardware (at least two physical Linux hosts), operating
   systems, CPU/memory, toolchain, process configuration and independent
   credentials. Include the serial rate, graph/stream sizes, recording length,
   expected sample counts, latency/throughput and memory/queue measurements.
   Choose meaningful performance acceptance bounds **before** the final
   qualification run; do not invent quantitative guarantees from a synthetic
   benchmark.
3. Freeze a useful reference diagram — for example, deterministic AM
   generation on a source host, demodulation/measurement on a processing
   host, and a numeric recording or supported observation. Freeze an
   **independent expected output** and tolerance envelope. Keep smaller
   separate tests for multiprocess feedback, nested causal memory, invalid
   cycles, mixed C++/Python traffic, blocked consumers, lost links, process
   restart and redeployment; record expected values or explicit faults.
4. Make shared fixture/conformance checks visible in CI and document where
   live two-host tests require opt-in test hardware. A test that cannot run
   in public CI must have repeatable local/host commands and archived results.

**Exit:** a reviewed matrix with no ambiguous claim that Python, Java or
Windows supports an untested distributed feature.

### Step 2 — Qualify the practical two-host workflow (G2)

<a id="feedback-loops-across-nodes--020-task"></a>

**Maintainer decision, 2026-11-28 — audio as the G2 workflow.** Host A
(headless) generates a deterministic audio test signal (tones and a chirp);
host B, with no devices, runs an equalizer (biquad bands) and records the
result. Qualification compares the recording with an independently computed
equalizer response (samples, per-band gain, ordering, gaps) and records
throughput, lag, CPU, RSS and queue occupancy; the recorded input and output
are played back afterwards for listening. The sustained per-step rate was
measured on one host (two local nodes): 8–192 kHz held in real time with exact
equalizer output, and 48 kHz still held with each node limited to 20 % of one
CPU. Decided: **48 kHz**, buffered streams (100 ms packets) and the bundled
`AudioEqualizer` schema element; confirm on the two G2 hosts with
`tools/measure_g2_audio_rate.py`; see [G2 audio chain](G2_AUDIO_CHAIN.md).

A live round trip (microphone on host A → equalizer on host B → speakers on
host A) is a 0.3.0 target. It is not possible in 0.2.0: headless nodes cannot
own hardware boundaries (only Studio's local runner and `s7hw` can, and
neither uses the network data plane); same-rate capture plus playback is
rejected by the hardware run profile; the static schedule makes host A wait
one network round trip per sample, with only one-sample causal memory to
pipeline it; and nodes pace on the UTC grid, not a device clock (see
[open problems](OPEN_PROBLEMS.md)).

1. Run a meaningful deterministic source on one physical headless host and
   process or simulate that signal on another headless host. Use the current
   S7 control/data paths and `s7ctl check`. The example must not need
   new audio/video hardware or four independent node processes.
2. Record or observe output using **existing supported functionality**;
   explicitly state whether Studio observation is live or based on recorded
   data. A new remote-observation API is not a hidden release gate.
3. Compare ordered values and derived measurements with an independent
   formula or external numerical reference and, where valid, the equivalent
   local model. Specify input, initial conditions, model time, sample rate,
   comparison tolerances and any wall-clock pacing differences.
4. Regress cross-node feedback with explicit causal memory in separate
   local multiprocess tests: memory placement, nested memory, invalid
   algebraic cycles, stale ordering and unsupported capabilities. Use
   [scheduler test settings](DISTRIBUTED_CAUSAL_SCHEDULE.md) for
   single-token feedback. Real cross-host loops add evidence but are
   **not mandatory**; packet arrival never defines causality.
5. Measure signal throughput, end-to-end lag, CPU, RSS and bounded queue
   occupancy on the two test hosts. No hard real-time claim is implied.

**Exit:** one reproducible engineering experiment with independently
checked results and observable data, plus passing scheduler/invalid-cycle
regressions. Do not block the release on three hosts or a complex loopback.

### Step 3 — Close D1/D2 lifecycle and security gaps (G3)

1. Finish Python split-profile listener/client and trusted-plaintext
   configuration only within the frozen D0 scope. Cover wrong identity,
   wrong endpoint/security scheme, unauthorized control and attempted
   policy downgrade. Reuse the shared wire/control fixtures.
2. Exercise the two-host forward chain, plus local mixed C++/Python
   processes and extra processes as needed for fan-out, asymmetric progress,
   backpressure, disconnect/reconnect, gaps, faults, controlled recovery,
   restart and redeployment. Check active revisions and stream state.
3. Inject failures into the **practical two-host chain** and small feedback
   regression tests separately. Check that missing samples are not invented,
   faults are reported, and completed-step output respects local
   publication semantics. Already-sent packets cannot be rolled back.
4. Use independently generated node/control credentials for the physical
   hosts via existing documented tools/manual provisioning. Demonstrate
   authorization with the correct control-purpose EKU and pinned fingerprint.
   **Do not** make a new cert-issuing program, GUI viewer, settings protocol
   or supervisor/restart service a release gate.
5. Include bounded stress/resource cases and relevant sanitizer checks;
   keep crash-persistent replay and exactly-once external actuation outside
   the contractual claim.

**Exit:** repeatable fail/recover scenarios with checked stream states and
precise, documented limits. Failure-injection success means predictable
failure semantics, not continuous operation through every fault.

### Step 4 — Close G1 and package G4

1. Re-run all applicable numerical tests, independently referenced
   oscillators/control examples, nonlinear validation, nested/rollback/rate
   checks and supported opt-in coupled integration. Preserve model
   initial-state, sample-time and comparison conventions.
2. Run the agreed education suite, reconciling the canonical lab
   diagrams, independent reference tests, source mappings, teaching
   guides and supported Studio interaction evidence.
3. Run Studio diagram/edit, viewer/analysis, lifecycle and distributed
   preflight regressions. Retain screenshots or recorded UI artifacts where
   a visual property matters. **Implement G4/P printing** of diagrams,
   recorded viewers and coherent snapshots from live viewers, to PDF and
   system printers, with layout/cancel/error tests and package checks.
   Verify the [required matrix](STUDIO_PRINTING_0.2.0.md). The separate
   signal generator instrument UI is not required.
4. Build the final source/version into Linux portable x86-64, Fedora 45 RPM,
   Ubuntu 26.04 DEB and Windows portable ZIP artifacts in their documented
   profiles. Check installed/relocated operation, dependencies, notices,
   licensing and SHA-256 checksums.
5. Run full applicable Linux and Wine suites, cross-language fixtures and
   relevant sanitizers on the candidate. Record unsupported tests as
   exclusions with reasons; **never count unfinished or skipped tests as
   passes**. Native Windows camera/audio/device evidence is distinct from
   Wine regression evidence.
6. Publish the practical two-host example — signal/model goal, diagram,
   independent result reference, observation or recording workflow —
   alongside the separate scheduler regressions and release notes. Record
   candidate SHA, platform, measurement provenance, limits and exact
   reproduction commands.

**Exit:** all G1–G4 acceptance records refer to one identifiable candidate,
or a documented maintainer-approved revision of the release contract.

## G4/P — mandatory printing acceptance

The 2026-11-20 scope amendment restores diagram and viewer-output
printing as a **0.2.0 release blocker**. Follow
[STUDIO_PRINTING_0.2.0.md](STUDIO_PRINTING_0.2.0.md) for supported
diagram/Scope/Phase Portrait/3D/live/analysis presentations, PDF output,
physical printing, coherent snapshot semantics, quality, cancellation,
platform and package evidence. This does not change G1–G3.

## Acceptance artifacts

Before tagging 0.2.0, gather:

| Artifact | Minimum contents |
| --- | --- |
| Numerical regression summary | Test command, candidate SHA, pass/fail/skip, independent reference and numerical envelopes |
| Educational qualification matrix | Core lab IDs; course/source status; canonical diagrams, independent oracles, negative tests, Studio evidence, package checks, tested candidate SHA and blocked/excluded reasons |
| Two-host engineering demonstration | Public signal/model diagram, independent reference and captured outputs, supported observation/recording workflow, host inventory, commands and performance results |
| Failure/recovery report | Scenario, injected fault, active revision, expected/actual stream status, output prefix, gap/recovery behavior and limits |
| Interoperability matrix | Supported C++/Python combinations, control/data profiles, fixtures and negative security cases; Java boundary explicit |
| Performance record | Rate, traffic, packet/batch settings, latency/lag, CPU, RSS, queue/log occupancy and reproducible host identifiers |
| Array/viewer qualification | Vector shape/type and causal fault tests, no-payload-copy local fan-out measurements, deterministic FFT/PSD and frame pixel oracles, Waterfall/Video Player saved-diagram and GUI evidence, lifecycle/resource bounds and candidate SHA |
| Printing qualification matrix | Supported diagram/viewer inventory, PDF and printer results, checked page geometry/symbols/legends/axes, snapshot consistency, failure/cancel cases, candidate SHA and platform |

| Release/package manifest | Version/SHA, artifact checksums, packaging and relocation checks, notices, CI/local results and platform exclusions |

A headline test count without the exact candidate and test selection is not
sufficient evidence. Release criteria take priority over attractive additions
or further optimization experiments. A proposed educational lab is not
release-qualified without checked evidence.

<a id="numerical-research-milestones--p1-planned"></a>

## Completed and retained research/baseline

The N0–N4 numerical investigations are delivered as separate research reports:
N0,
Phase 1,
Phase 2 and
Phase 3. Results include limitations
and negative experiments. Production Euler substeps and coupled
Gauss–Legendre are implemented separately under
[COUPLED_INTEGRATION.md](COUPLED_INTEGRATION.md). The initial integrated
cross-node scheduler and its research are in
[DISTRIBUTED_CAUSAL_SCHEDULE.md](DISTRIBUTED_CAUSAL_SCHEDULE.md).
The [integrator review](INTEGRATOR_REVIEW_2026-11-17.md), [sample-rate
contracts](../../doc/S7_Sample_Rate_Model.md), [frame services](FRAME_TRANSPORT.md),
[hardware qualification](HARDWARE_IO_LIVE_TESTS.md) and
[Studio analysis](STUDIO_ANALYSIS_TESTING.md) likewise supply existing
baseline/evidence, not new feature assignments.

For historical task breakdowns (B1/B2, N0–N4, R1–R7, S1–S3, F1, H1,
X1–X3, U1–U5, T1, PKG, Q1 and D0–D5), consult this file's Git history
before the **2026-11-18 scope revision** and the original linked design
documents. This condensed work plan intentionally keeps **only** active
0.2.0 acceptance work.

## Stop rule and release decision

Stop accepting unrelated new capabilities into 0.2.0 **except the explicit 2026-11-23 G1/V, G4/W and G4/V amendment**. Fix regressions or
inconsistencies revealed by G1–G4; do not require production camera/video I/O,
FFmpeg/GStreamer integration, PKI, remote administration, signal-generator,
full tensor/video/spatial processing or general parallel/multi-rate features
to close a gate. **G4/P printing explicitly remains required for both new viewers.** Multi-host feedback stress tests are optional
additional evidence, not the pre-MVP showcase. Any substantive gate change needs an explicit
maintainer decision, an updated contract and a visible release-note exclusion.
