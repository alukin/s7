# S7 0.3.2 — observation, sampled feedback and portable experiments

Proposed maintenance release • 2027-01-02 • **HOLD pending evidence**  
Baseline [v0.3.1](https://github.com/alukin/s7/releases/tag/v0.3.1). Reviewed main at ed395f5723e54e7dba49fb653733a4b2ac9f6b90. No results below constitute candidate qualification. Keep the 0.4.0 compiler work separate.

The goal is to let an independent Windows user download one archive, run a closed-loop model with several integrators and compare correctly indexed trajectories without writing an exporter. Preserve the physical model when changing numerical methods.

## 01 — Capture the failures before changing behavior

- Keep the original five cases and output files as an external baseline if their authors supply them. Record the actual source revision, initial conditions, compiler, local patch, diagrams, exporter, MATLAB scripts, tolerances and first CSV rows. Do not assume the original build was v0.3.1. Do not redistribute student materials without consent.
- Independently reproduce with repository-owned fixtures now. Test the same diagrams on v0.3.1 and the candidate. Attach raw traces and exact diagnostic strings. Track external reproduction separately.
- Diagnostic controls assuming initial state (1,1,1): for A=[-1 1 0;0 -100 1;0 0 -1000], h=.005, norm((expm(h*A)-I)*x0)=1.0681127053. Lorenz (10,28,8/3), h=.00025: comparing high-accuracy solutions at t and t+h for t=0:h:5 gives RMS vector difference .02140162 and peak .10532009. These reproduce reported magnitudes. They do not identify the offending layer. Never select a lag by optimizing agreement.

## 02 — Give every observed value a sample coordinate

[Runtime](../s7core/src/runtime.cpp) publishes the initial memory output on the first step. [Scalar observation](../s7observe/src/observe.cpp) attaches the completed outer step count and its time. [Recording](RECORDING_FORMAT.md) already specifies a zero-based sample index. Check these paths separately. Do not shift already correct files.

- Preserve existing step count and elapsed model time. Add explicit validity, domain identity, zero-based published sample index and optional sample time derived from the exact rate of the producing domain. Before first publication report no published sample. Keep model delay in the signal itself. Keep time absent without a time base.
- Carry through probes, snapshots, Studio plot/export and CLI. Document old and new fields and rate conventions. Keep existing recording formats readable. Do not subtract one globally from all timestamps. Held ports retain their last index. Full-rate recording captures every publication even when snapshots skip intermediate samples.
- Test Constant(1) → Euler(x0=2, dt=1/8) → Gain(3) at 8 Hz. After 1,2,3 calls, indices are 0,1,2 and times 0,.125,.25. Outputs are 2,2.125,2.25 and 6,6.375,6.75. Assert raw port, probe, native recording, Studio and CSV agreement. N publications end at index N-1. Specify inclusion of the final endpoint.
- Cover failed step/retry, reset, scalar and array numbering, decimation, block execution and 50/100 Hz domains. Check existing sweep and numerical baselines before updating any expected values.

## 03 — Separate controller decisions from solver trials

Start with [the RC relay benchmark](../../s7_numeric_correctness/hybrid/README.md) and [coupled integration](COUPLED_INTEGRATION.md). The direct trial replay guard and feedback crossing numerical policies are separate checks. All 16 documented delayed Gauss cases were rejected. A delay changes the model and cannot be a universal diagnostic suggestion.

### Required semantics

At publication n, read x[n] and previous relay memory q. Evaluate the sampled decision u[n]=H(x[n],q) once. Hold **only that command** while evaluating f(x_trial,u[n]) at all substeps, Picard iterates, Newton residuals and Jacobian probes. Stage the new memory and plant state and commit together on success. A failed trial must leave no extra switch, history update or external effect. A retry must match a clean run. The current command acts over this interval with no extra latency.

- Represent the sampling boundary explicitly in the graph or element contract. Derive the same trial dependencies in validator, compiler and runtime. Keep the actual plant feedback varying. Do not silently freeze every stateful element or change existing diagram semantics. Reject unsupported side effects, unresolved algebraic loops and unsafe policy crossings with the exact offending path and a valid remedy.
- Audit both trial dependency discovery and numerical-region cycle checks. A boundary may cut trial dependence without cutting the causal execution dependency. Prove that delayed and same-step decisions use the intended samples. Keep autonomous event localization outside this patch. Do not advertise sampled feedback as continuous threshold detection.
- Run direct sampled and explicitly delayed variants for Euler m1, Euler m16, implicit trapezoid and two-stage Gauss–Legendre. Preserve the existing one-way rail replay as a separate propagation control. Add exact-threshold equality, repeated input, rejected solve and retry, nested graph and unchanged invalid-graph tests. Compare plant states against each method's independent recurrence. Compare decisions with the reference computed from that method's published state. Count accepted relay updates, not RHS calls.

### Thermostat acceptance fixture

Use a single thermal pole with constant ambient and heater over each interval. For equilibrium E=T_ambient+K*u, use T_next=E+(T-E)*exp(-h/tau). Document tau, K, initial temperature, relay memory, threshold equality and ordering of the ambient change. Use 19/21 °C thresholds, ambient 15→10 °C at 600 s, duration 1200 s and h=.1,.05,.025 s. Include an off-grid disturbance with an explicit sampling convention.

Compare (a) exact continuous crossing times, (b) exact flow with sampled relay and (c) numerical flow with sampled relay. Report switch indices, missed/extra edges, on-time, peak temperature and RMS/peak errors. Replay fixed commands to isolate propagation. Do not infer an integrator defect from a shifted switching sequence alone.

## 04 — Windows download to first reproducible result

Build on the [portable workflow](WINDOWS_BUILD.md) and [installation guide](INSTALL.md). Retain x86-64 UCRT, Studio, runtime, CLI and PortAudio profile. State SDR limitations. Keep native GCC developer builds distinct from the supported binary download.

1. Build Release from a clean source and recorded dependency set using the existing cross-build scripts. Archive the exact package inventory and checksums for rebuilds. Reproduce the reported Boost/libquadmath noexcept conflict with original headers and compiler before choosing a fix. Add a minimal compile check and F128 recording round trip. Avoid global header overrides.
2. Ship one versioned ZIP with a single obvious launch location, short START-HERE instructions, bundled labs, examples and all runtime, plugin and QML dependencies. Put a prominent Windows ZIP link and three steps (extract all, open Studio, run the first lab) on the release page and in the README. Keep source build instructions separate.
3. Include a tested batch example using installed s7runtime and fixed diagrams or supported parameter overrides. Provide a Windows launcher that works from another current directory, writes to a user-writable folder, preserves error logs and returns failure on incomplete runs. Export MATLAB-readable CSV with sample index, rate metadata, units, method and run manifest. No compiler, MSYS2, Python, MATLAB or custom C++ exporter required to generate results.
4. Qualify the actual extracted ZIP on clean native Windows 10 and 11 x64 as a standard user without developer PATH entries. Test spaces and Cyrillic paths, offline launch, opening a bundled diagram, simulation, plotting, saving, reopening, batch runs and CSV comparison with Linux. Check absence of an audio device and test a real stream separately when available. Record actual OS builds, launch warnings and signing status. Never instruct users to disable OS protections.
5. Keep Wine CTest, relocation, DLL inventory and F128 checks. Record native results separately. Verify the ZIP digest against the artifact actually tested and publish SHA256SUMS.

## 05 — Release and independent retest

- Run the [0.3.1 gates](RELEASE_0.3.1_WORKPLAN.md) against the same candidate revision, plus 01–04. Keep a ledger with SHA, build profile, exact command, expected and observed values, logs and PASS/FAIL/BLOCKED for each platform. Require a clean candidate rerun after fixes.
- Repeat the oscillator, Van der Pol, thermostat, stiff triangular system and Lorenz. Publish initial conditions, component scaling, reference tolerances, common grid, sample count and per-component errors. Measure oscillator energy and phase, fast transition timing and short-horizon Lorenz error. Use analytical references where possible. Distinguish fixed-step accuracy from wall-clock deadlines.
- Update version, changelog, installation links, observation contract, diagrams and diagnostics. Explain how to check older exports. Publish only after qualification and release authorization. A passing Wine build alone does not establish native readiness.
- After publication invite the original researchers to rerun the unchanged baseline first and the new sampled-controller variant separately. Include the exact ZIP link, digest, reproducible example, expected first rows and a short reporting template. Request discrepancies as well as improvements. Keep original and corrected tables side by side. External confirmation follows release.
