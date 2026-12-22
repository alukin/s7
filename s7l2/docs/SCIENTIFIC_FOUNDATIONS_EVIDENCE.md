# Scientific foundations evidence

[Work plan](SCIENTIFIC_FOUNDATIONS_PLAN.md) · [Revised review](SCIENTIFIC_FOUNDATIONS_REVIEW.md)

**2026-12-22 · [SF09 GO](#sf09-compiler-entry-assessment)** — Oleksiy Lukin approved starting 0.4.0 compiler development after the [independent SF08 review](SCIENTIFIC_FOUNDATIONS_SF08_REVIEW.md).

## SF00 baseline

**SF00 complete.**

Baseline recorded on 2026-12-20. The frozen source is
`e3c39d8b9b682d4ec2203d3684fa5e4bbc4e2099`. The diff from
`v0.3.0` (`f4cec1ea30137b42d96bfd4da456aa5698dac989`) contains documentation
only. The baseline was built in a clean detached worktree. The pending
release-documentation edits in the main worktree were outside the test run.

Environment recorded with `python3 tools/ai/env_probe.py --output …`:
Fedora Linux 45 x86-64, kernel `7.3.9-300.fc45.x86_64`, GCC `16.2.1`,
CMake `4.3.0`, Ninja `1.13.2`, Python `3.15.3`. Release configuration,
Studio off and SDR on. PortAudio 19, PipeWire 1.6.12 and SoapySDR 0.8.1
were enabled by auto-detection. The installed SDK test dependencies include
FFTW 3.3.10, GStreamer 1.28.10 and FFmpeg libavcodec 63.1.103.
C++ test executables registered through `s7_add_test_executable`
retain assertions in Release. Codex inspected and ran the baseline. The
independent critical-case results are recorded under [SF08](#independent-review-record).

From a clean checkout at the pinned revision, use a fresh `build` directory:

```sh
cmake -S s7l2 -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DS7_BUILD_STUDIO=OFF -DS7_BUILD_GUI_REGRESSION_TESTS=OFF
cmake --build build --target build-tests --parallel 4
ctest --test-dir build --no-tests=error --output-on-failure --output-junit baseline.xml -j 2
```

CMake reported `S7_BUILD_GUI_REGRESSION_TESTS` unused with Studio disabled.
The initial CTest run reported 201 passed, 23 failed and no skips in 232.71 s.
Every failure was in a Python unit, mixed-node, or Python-assisted network
case. Seventeen failure logs explicitly reported missing `h2`. The other six
reported empty or invalid status responses from the Python node. The C++
causal, numerical and observation fixtures and the BR-A, BR-S and BR-V SDK
and replay fixtures all passed on the initial run. The video and GStreamer
SDK wrappers each ran six passing nested CTest cases. The 16 Python tests
for `tools/ai` also passed separately.

The repo's [Python network requirements](../../s7py/requirements-network.txt)
list `h2`. The retry uses an isolated Python user base because the mixed-node
scripts set `PYTHONPATH` for their own source. These are the repair and retry
commands with the resolved package versions pinned for reproduction:

```sh
sf00_python="$PWD/build/sf00-python"
sf00_site=$(PYTHONUSERBASE="$sf00_python" python3 -c 'import site; print(site.getusersitepackages())')
python3 -m pip install --no-cache-dir --target "$sf00_site" \
  h2==4.4.1 hpack==4.2.0 hyperframe==6.1.0
PYTHONUSERBASE="$sf00_python" ctest --test-dir build --rerun-failed \
  --no-tests=error --output-on-failure --output-junit retry.xml -j 2
```

The same 23 cases passed on retry in 85.21 s. The combined result is
**224 passed, zero unresolved failures, zero skips**. The retry used the
same binaries and unchanged tests. The initial and retry JUnit reports,
console logs and environment record are retained locally outside Git.

Selected numerical outputs from the original baseline run:

| Test | Observed result under the existing test contract |
| --- | --- |
| `s7tests_linear_scalar_smoke` | Euler scalar max errors `0.00995017` at `h=0.01 s` and `0.00498752` at `h=0.005 s`. Observed order `0.996398`. |
| `s7tests_diagram_harness_smoke` | The saved scalar-decay fixture reported max absolute error `0.00995017` under its existing index convention. |
| `s7tests_linear_examples_smoke` | Saved RC discharge max errors `1.84016e-4` and `9.1989e-5` at `h=0.001` and `0.0005 s` for both Euler and symplectic. Gauss at `h=0.001 s` reported `2.10942e-15`. |
| `s7tests_symplectic_oscillator_smoke` | Plain-Euler amplitude matched its discrete growth law with max relative error `2.9394e-12`. Symplectic amplitude ranged from `0.99975` to `1.00025` over 50,000 steps. |

## Claims and coverage

Test names in the table are CTest names. Run an individual row with
`ctest --test-dir build -R '^<name>$' --no-tests=error --output-on-failure`.
An SDK wrapper may build and run its own registered cases. Unless otherwise
noted, the verification environment and tested revision are the SF00 baseline
above. These fixtures are deterministic and use no random seed. Existing test
thresholds are recorded as implemented. SF05 and SF06 own the new prediction
sheets and error budgets.

| Claim | Contract and implementation | Existing fixture, independent oracle and acceptance rule | Evidence status and gap |
| --- | --- | --- | --- |
| SF00.1 · Typed validation and explicit causal memory | [Formal model](../../doc/S7_Formal_Model.md#causal-memory), [runtime architecture](../../doc/S7_Runtime_Architecture.md#cycle-analysis), [validator](../s7core/src/validation.cpp) and [compiler](../s7core/src/compiler.cpp). Remove causal-memory dependencies for instantaneous cycle analysis. | [`s7core_smoke`](../s7core/tests/core_smoke.cpp) rejects type mismatches and direct cycles, including a cycle inside an SCC that also has memory. The memory-breaking counterpart executes. [`s7core_causal_order_smoke`](../s7core/tests/causal_order_smoke.cpp) checks legal flattened order, rejects missing, duplicate and dependency-violating entries, and checks exact outputs. | Existing regression coverage. General hypotheses and mapping to validator, runtime and element obligations belong to SF03. |
| SF00.2 · Composition, rate and instance state | [ADR-024](../../doc/S7_Architectural_Decisions.md#adr-024), [sample-rate model](../../doc/S7_Sample_Rate_Model.md), [flattening](../s7core/src/flatten.cpp), [rate resolver](../s7core/src/rate_inference.cpp) and [compiler](../s7core/src/compiler.cpp). | [`s7core_nested_flattening_smoke`](../s7core/tests/nested_flattening_smoke.cpp) covers mixed direct and memory paths, named errors, internal and outer cycles, retained rates, trace equivalence to inlining and nested failure behavior. `s7core_rate_inference_smoke`, `s7core_model_time_smoke` and `s7core_round_trip_smoke` cover resolvable rates, timestamps and the local oversampling round trip. [`s7tests_linear_scalar_smoke`](../s7tests/linear_scalar_smoke.cpp) compares two fresh runtimes exactly. | Existing fixture coverage. Flattening inheritance in the general argument belongs to SF03. Reset and instance isolation of the closed A/B fixture remain SF04 work. |
| SF00.3 · Old-state reads and admissible schedules | [Local state and causal memory](SIMULATION_MODEL.md#local-state-and-causal-memory), [review recurrence](SCIENTIFIC_FOUNDATIONS_REVIEW.md#closed-system-with-no-external-source), [compiler](../s7core/src/compiler.cpp) and [`NodeRuntime::step_domain`](../s7core/src/runtime.cpp). This phase publishes the current slot, evaluates direct feedthrough, stages each scalar memory output and immediately restores its published value. | `s7core_smoke` checks an F64 Delay/PreviousValue chain against exact four-step traces in both declaration orders. `s7core_causal_order_smoke` checks exact initialized and staged publications, including a three-sample delay. [`s7core_trapezoid_smoke`](../s7core/tests/trapezoid_smoke.cpp) and [`s7core_coupled_integration_smoke`](../s7core/tests/coupled_integration_smoke.cpp) exercise coupled oscillator cases with reversed insertion order. [`s7core_array_memory_smoke`](../s7core/tests/array_memory_smoke.cpp) directly connects two mixed F32-array/F64-scalar memories at 100 Hz, checks that array and scalar reads agree inside `step()`, and checks five exact publications from `(10, 20)` with updates `(old_last+1, old_first+2)`, including repeated faults. | Partial coverage. SF04 still needs both actual memory execution orders for the closed A/B diagram and direct-memory fixture, logged input reads and five exact publications, reset, independent instances, an interchangeable feedthrough DAG, an in-place negative control and the disposable publication mutation. Existing cases do not instrument the actual order of the reviewed A/B recurrence. |
| SF00.4 · Numerical trial isolation, failure and retry | [Trapezoid contract](TRAPEZOID_INTEGRATION.md#solver-and-supported-envelope), [coupled integration contract](COUPLED_INTEGRATION.md#eligible-regions-and-failures), [ADR-021](../../doc/S7_Architectural_Decisions.md#adr-021), [ADR-029](../../doc/S7_Architectural_Decisions.md#adr-029) and [runtime](../s7core/src/runtime.cpp). | `s7core_trapezoid_smoke` checks the 64-iteration, native-component fixed-point solver for explicit nonconvergence at `h=1`, decay coefficient `−4`, unchanged output and step count across two attempts, and successful retry at `h=0.1` against `1.05/0.95`. `s7core_coupled_integration_smoke` has a failed nonlinear solve, nonfinite-input retry and restored derivative checks, with independent Padé checks for the linear transition. Gauss stage settings are relative and absolute state tolerance `1e-13` with a `16ε` rounding term, normalized residual ≤ `1`, and a cap of 12 Newton iterations. [`s7core_step_rollback_smoke`](../s7core/tests/step_rollback_smoke.cpp) checks partial-step faults and supported exact retry behavior. | Existing fixture coverage. SF04 must trace all proof obligations, including unrelated-state isolation and solver trials. Arbitrary private element state and physical effects are outside the output rollback guarantee. Multi-rate rollback is per domain step. |
| SF00.5 · Observation and saved-graph alignment | [Runtime architecture](../../doc/S7_Runtime_Architecture.md#observation-is-external), [simulation model](SIMULATION_MODEL.md#local-model-time-and-finite-runs), [diagram plan](VISUAL_NUMERICAL_TESTS_PLAN.md#2-headless-diagram-runner--implemented-2026-10-15), [observation service](../s7observe/src/observe.cpp) and [headless diagram harness](../s7tests/diagram_harness.hpp). | [`s7observe_smoke`](../s7observe/tests/observe_smoke.cpp) checks coherent same-step reads and wrong-thread rejection. [`s7tests_diagram_harness_smoke`](../s7tests/diagram_harness_smoke.cpp) loads `euler_scalar_decay.s7diagram` and its probe sidecar (`x:0`), samples steps 1–100 at 100 Hz, compares against `exp(−k h)` with max error ≤ `0.01`, checks final model time and compares two 50-step traces exactly. [`s7tests_linear_examples_smoke`](../s7tests/linear_examples_smoke.cpp) explicitly checks publication `k` against physical state at `(k−1)h` and reported model time at `k h`. | Existing coverage for both recorded conventions. The older decay harness uses a coarse bound and a one-step-shifted reference for causal memory, so its result does not establish exact sample alignment. SF05–SF06 must pin the mapping before deriving bounds. Studio cases were outside this headless baseline. |
| SF00.6 · Conservative oscillator and dissipative decay | [Numerical test methodology](../../doc/S7_Numerical_Modeling_Test_Plan.md#5-stage-1-----linear-systems-from-simple-checks-to-large-coupled-models), [simulation model](SIMULATION_MODEL.md#accuracy-and-examples), [reference formulas](../s7tests/linear_reference.hpp) and [integrator contracts](INTEGRATORS.md). | `s7tests_linear_examples_smoke` checks the saved Gauss oscillator at `h=0.001 s` against `cos(1)` at publication 1001 with error `<1e-9`. The saved normalized RC discharge starts at `1 V` with zero drive and `RC=1 s`. Its `state:0` is compared with `exp(−(k−1)h)` for 10 s, with max error `<0.05` and Euler/Symplectic refinement ratio in `(1.8, 2.2)` at `h=0.001` and `0.0005 s`. `s7core_coupled_integration_smoke` checks F64 Gauss oscillator refinement at `h=0.2, 0.1, 0.05 s`, relative energy drift `<1e-9` and long-run phase error `<2e-5 rad` at `h=0.1 s`, and lossless RLC energy drift `<1e-10`. [`s7tests_symplectic_oscillator_smoke`](../s7tests/symplectic_oscillator_smoke.cpp) verifies expected Euler amplitude growth and bounded symplectic amplitude. | Existing numerical coverage. The saved oscillator and RC diagrams are fixture candidates for SF05. SF05 must commit independent predictions and unit assumptions. SF06 still needs aligned three-rate, per-observable budgets on the selected diagrams, including dissipated-power sign, roundoff and solver error, and a perturbation the checks detect. SF07 owns the end-to-end audit of the selected diagrams and physical claims. |
| SF01 · Applicability of scientific results | [Annotated primary sources and applicability](../../doc/S7_Scientific_Foundations_Sources.md). Each entry identifies the source assumptions and the relevant S7 contract. | Source review distinguishes initialized recurrences, ideal FIFO denotations, bounded progress, physical power balance and numerical approximation. It includes the fair/maximal execution conditions and the restrictions on bounded Kahn network scheduling. | Complete. The formal model uses the literature boundaries. |
| SF02 · Definitions of execution, physical model and numerical realization | [Formal model](../../doc/S7_Formal_Model.md#execution-physical-model-and-numerical-realization), [admissible schedules](../../doc/S7_Formal_Model.md#evaluation-semantics), [closed A/B example](../../doc/S7_Formal_Model.md#closed-ab-example) and [sample indexing](../../doc/S7_Formal_Model.md#numerical-realization-and-sample-indexing). | Checked the documented five publications and next states by exact integer evaluation in both memory orders. Checked both in-place negative controls, the two admissible branch orders and the first two step-to-sample index pairs. The formal model and review tables agree. | Complete. These are document-level checks of the definition and oracle. Runtime conformance of the new fixture is SF04. |
| SF03 · Local determinism | [Local theorem](../../doc/S7_Formal_Model.md#local-determinism) and [SF04 conformance handoff](SCIENTIFIC_FOUNDATIONS_REVIEW.md#sf04-conformance-handoff). The proof fixes initialized instance state, input history, activation and arithmetic in one ordinary local rate domain. It establishes existence under the stated completion conditions, uniqueness of the successful boundary pair, schedule independence and inheritance by flattening. | Exact integer evaluation checks all five A/B publications, both peer inputs and both staged values in both orders, the first divergent reads under in-place updates, and all three direct-branch outputs under both admissible orders. | Proof and handoff complete. The independent review confirmed the conditional proof. The selected C++ cases are recorded under [SF04](#sf04-local-runtime-conformance). |
| SF04 · Local runtime conformance | [Implementation trace and test record](#sf04-local-runtime-conformance). | Both actual memory activation orders, both feedthrough branch orders, independent instances, reconstruction from initial state, a publication-visibility mutation, and scoped trial and rollback regressions. | Complete for the planned cases. 12 tests passed at the recorded source revision. SF08 reproduced the critical cases. |
| SF05 · Physical predictions | [LC oscillator and RC decay prediction sheets](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md) with fixed fixture hashes, signed port mappings, continuous solutions, exact Gauss updates, sample alignment and error budgets. | The repository's static diagram validator passed for both files. A 75-digit decimal calculation checked the exact maps against direct solutions of the linear two-stage equations, confirmed the predicted refinement intervals and checked both sign perturbations. | Prediction and oracle handoff complete. SF06 owns measured numerical errors and SF07 owns the reproducible saved runs and physical evidence. |
| SF06 · Numerical realization | [Gauss conformance test](../s7tests/gauss_predictions_smoke.cpp) and [numerical results](#sf06-oscillator-and-rc-numerical-conformance). | The 5, 10, and 20 Hz rates gave fourth-order LC phase and RC voltage convergence at the same physical endpoint. The saved 1 kHz integration rate met the discrete, energy, power and alignment budgets. Both reversed signs failed the original state comparison at step 2. | Complete. Five selected headless tests passed at the recorded revision. |
| SF07 · Saved experiments and physical evidence | [Saved experiments and audit](#sf07-saved-diagram-experiments-and-physical-evidence), [hardware I/O contract](HARDWARE_IO.md). | Both saved 10-second Gauss diagrams met the SF05 bounds. FN07 reproduced matched circuit and spring traces. Two offline BR-A replays matched the sample oracle and exported identical bytes. | Complete. The H8 records support the named profiles within their recorded limits. LC, RC and analog accuracy claims without independent measurements remain unvalidated. |
| SF08 · Clean reproduction and review | [Reproduction record](#sf08-clean-reproduction-and-review) and [differential fixtures](SCIENTIFIC_FOUNDATIONS_DIFFERENTIAL.md). | The clean headless suite passed all 228 tests. Gauss summaries and BR-A export matched SF07. Pinned differential cases include exact decisions, scoped failures and frozen bounds for approximate outputs. | Complete. The independent reviewer passed all 21 selected tests twice and detected both intentional failures. [Review record](#independent-review-record). |
| SF09 · Compiler readiness | [Assessment and recommendation](#sf09-compiler-entry-assessment). | Claim-by-claim review against the scientific foundations entry criteria, including accepted H8 evidence. | **GO** for 0.4.0 compiler development. Oleksiy Lukin, 2026-12-22. |

SF05 selected the existing F64 Gauss oscillator and RC discharge diagrams.
The scalar decay fixture is included to locate the current harness coverage.

| Fixture | SHA-256 | Existing observations |
| --- | --- | --- |
| [Gauss oscillator](../examples/2int_osc_gauss.s7diagram) | `596712ae911a2ffde9fe1657c40ae47b914acc6f7e51e5946002f73a00821419` | `eulerintegrator_1:0` in the saved-graph test. Initial state `(1, 0)` and 1 kHz. The complementary state is `eulerintegrator_2:0`. |
| [Gauss RC discharge](../examples/linear/rc_discharge_gauss.s7diagram) | `5ec0911f587fa828f13f9d674975348eea6fdd3032562d68eaf9357613d20d76` | `state:0` voltage, `source:0` input, 1 kHz and zero drive. |
| [Decay harness diagram](../s7tests/diagrams/euler_scalar_decay.s7diagram) and [probe sidecar](../s7tests/diagrams/euler_scalar_decay.probes.json) | `b060e6affebbfe1cc8377afb40a61bc9d8caacf380b731bfedbb454f2ed862c3` and `4367d59c6952cca879631d2196766ab902638544b1fe875dc792c08b80e7818a` | F64 `x:0`, 100 Hz and initial state 1. |

## Accepted 0.3.0 H8 evidence

The maintainer accepted H8 for the published 0.3.0 preview. The
[tagged release record](https://github.com/alukin/s7/releases/tag/v0.3.0)
identifies the physical measurements as earlier bench evidence. The source contracts
are the [provider and run interfaces](../s7hardware/include/s7/hardware.hpp),
[host binding](../s7hardware/tools/s7hw.cpp), [audio and I/Q replay](../s7hardware/tools/capture_replay.cpp),
and the [packed frame adapter](../s7video/src/packed_source.cpp). SF00 audited
the retained records and fixtures. Physical acquisitions were not repeated.

| Claim | Baseline reproduction and acceptance rule | Accepted bench record and tested revision | Limit |
| --- | --- | --- | --- |
| H8 BR-A · F32 stereo | [`s7hardware_audio_capture_replay` and `s7hardware_audio_sdk_capture`](../s7hardware/tests/audio_capture_replay.py), and `s7runtime_hardware_sdk_capture` for the hosted path. The [saved graph](../examples/hardware/br-a/capture.s7diagram) and [11-frame recording](../examples/hardware/br-a/stereo.json) run at 48 kHz. Exact comparison at every sample with `left[n−1] − right[n]/2`, initial left `0.25`. File/SDK tests exercise chunk positions, timestamps, failure prefixes and no playback. | [Fedora 45 BOMGE record](performance/bomge_audio_2026-12-14.json), Dec 14, base `c62932f0131d2c484f24882ac323b21e53553d1c` with local audio changes. Native PipeWire recorded 4,800 F32 stereo frames at 48 kHz in 38 transfers. Live/replay bytes and the independent calculation matched. | The full dirty source revision cannot be recovered from the base SHA alone. First hardware timestamp and clock domain were unknown. The record includes diagram, recording and output hashes. |
| H8 BR-S · C32 I/Q | [`s7hardware_iq_capture_replay` and `s7hardware_iq_sdk_capture`](../s7hardware/tests/iq_capture_replay.py). The [saved graph](../examples/hardware/br-s/receive.s7diagram) and [11-frame C32 fixture](../examples/hardware/br-s/received.json) run at 2.4 MHz and compare both lanes and indices exactly to `x[n] − x[n−1]/2` with zero history. SDK capture/replay exports must also be byte-identical. Metadata, partial reads, faults and single-boundary admission are checked. | [SDR bench record](performance/sdr_h4_br_s_2026-12-15.json), Dec 15, `36fdb9a8fe7e37cef9c666cbad36934f19c8ea78`. Two LibreSDRs and the USB Pluto supplied 4,096 C32 samples each. Live and file replay matched byte for byte and matched the independent FIR reference. | Hardware timestamps and loss counters unavailable. The record retains native formats, readbacks and hashes. It supports the named receive setups. |
| H8 BR-V · Packed frames | [`s7video_sdk_smoke`](../tools/test_video_sdk.sh) builds the out-of-tree video SDK and runs `s7video_br_v` and the packed replay check. The [saved graph](../s7video/examples/br_v.s7diagram), [manifest](../s7video/examples/br_v_capture.json) and [RGB24 input](../s7video/examples/br_v.rgb) specify five 5×3 frames at 25 fps with stride 16 and variable PTS. A separate pixel calculation checks every pixel of the 3×2 Gray8 crop, including padded RGB24 and limited-range YUY2 cases. | [Fedora 45 UVC record](performance/br_v_webcam_2026-12-14.json), Dec 14. Exact tested source SHA unrecorded. `36fdb9a` adds the record. The GS-V2 camera graph hash matches the baseline file. Across 24 frames at 640×480 YUY2, all 1,843,200 Gray8 output pixels matched live, replay and independent limited-range luma expansion. | The recording preserves a two-frame sequence gap and GStreamer PTS. 14.94 fps measured against a 30 fps negotiated profile. The 31.99 ms median was capture-to-output handoff. Display presentation was outside the measurement. The record retains input and output hashes. |

SHA-256 of the checked-in BR fixtures, at the pinned baseline:

| Profile | Diagram | Input |
| --- | --- | --- |
| BR-A | `6e252a62554e6213d87c0282d1227facb565dd8994988c88c1e4690e65deee7e` | `cddeb95b54e1054ef4bbc88232ef534342f6fdcbd6e59d89e7faa5208e13f8d4` |
| BR-S | `5051144bab1bd9e82b374a3618144b29e9b6e86ea0d0cf6548f54dd9087b4f62` | `dd6e02cfe7d5cdba5795469b076b3230623e2c769b474be8b0a9836d5b4136f8` |
| BR-V SDK | `a198ec1acc903d9b745ba41c00b818f7ef7d6cc603e00594790eca6098fe1868` | Manifest `718f78a34880f36e58601c89013f2b0f0ed10d5e9b9c21eaef647337a2127794`, payload `62b57c763393a3db8d73b2ef1110a1f3c3f7d3fbacb13252984c8b3eb9c03fb3` |
| BR-V camera | `0caa09b8f2924fdfcbbafecb2a4811c3f10cd100cc535c02cb1a4e6ba7c56cf9` | See the retained bench record for the raw input and manifest hashes. |

The BR-A and BR-S baseline graph hashes also match their bench records. The
bundled replay fixtures exercise the same contracts with synthetic inputs.
Access to original physical recordings and calibration records would be needed
to reproduce the physical comparisons independently.

## SF04 local runtime conformance

**SF04 complete.** Tested C++ source `64e9746bdaf227b883db6c72eb4d3f8608ee31f1`
on 2026-12-21 in an isolated snapshot. Fedora Linux 45 x86-64,
GCC 16.2.1, CMake 4.3.0 and Ninja 1.13.2, Release with Studio disabled.
The fixtures use fixed inputs and no random seed. Codex ran and inspected
the tests. See [SF08](#independent-review-record) for the independent reproduction.

The implementation trace below uses the [SF03 local theorem](../../doc/S7_Formal_Model.md#local-determinism)
and the [independent A/B and direct-branch oracles](SCIENTIFIC_FOUNDATIONS_REVIEW.md#sf04-conformance-handoff).

| Obligation | Implementation and executable check |
| --- | --- |
| Effective driver and rate constraints survive flattening. | `check_schema_impl` expands nested instances before resolving types and rates. `ConnectionRulesValidator` checks port references, compatible types and driver counts. `Compiler::compile_impl` binds consumers to the ultimate driver behind each forwarding port. The nested fixture exercises mixed paths, inlining and invalid ports. The new fixture rejects two compatible sources connected to one input. [Flattening](../s7core/src/flatten.cpp), [validator](../s7core/src/validation.cpp), [compiler](../s7core/src/compiler.cpp), [nesting tests](../s7core/tests/nested_flattening_smoke.cpp), [local fixture](../s7core/tests/local_conformance_smoke.cpp) |
| Direct dependencies determine the admissible orders. | `CycleRulesValidator` forms SCCs only in the direct-feedthrough subgraph. `CausalScheduler` topologically sorts the direct elements. Explicit orders must contain every direct element exactly once and preserve every dependency. `s7core_smoke` and `s7core_causal_order_smoke` cover the rejection paths. The new fixture records both interchangeable branch orders, compares all three outputs and rejects a join scheduled before its right input. [Validator](../s7core/src/validation.cpp), [compiler](../s7core/src/compiler.cpp), [local fixture](../s7core/tests/local_conformance_smoke.cpp) |
| Initialization, instance ownership and held inputs. | The factories create fresh state for each compilation. The direct-branch fixture changes its external sample between steps. The A/B fixture interleaves two separately compiled runtimes and recompiles the same schema to reproduce the trace from initialization. For arbitrary elements, single-valued transitions and stable inputs remain obligations of the element and profile. [Element contract](../s7core/include/s7/element.hpp), [local fixture](../s7core/tests/local_conformance_smoke.cpp) |
| Staging preserves the current memory publication. | `build_domain` groups memory elements by whether their complete state is published, then builds the matching output ranges. The two test memories are in the same group. `step_domain` publishes the current slot, runs the causal and numerical phases, stages each scalar candidate and restores that memory's output before the next activation. It selects the new slot on success. Its values become visible at the start of the next step. The tests record actual calls, inputs and staged values in both orders. The existing mixed array/scalar memory test covers its separate slot path. [Runtime](../s7core/src/runtime.cpp), [local fixture](../s7core/tests/local_conformance_smoke.cpp), [array fixture](../s7core/tests/array_memory_smoke.cpp) |
| Publication, observation and failure limits. | The observation service reads on the stepping thread. `roll_back_step` restores the previous publication and retains the staged continuation from the last successful step. The fault and repeat handlers apply the narrower ADR-029 contract to private state. The passing path and the scoped failure paths are exercised separately by the observation and rollback regressions. [Runtime](../s7core/src/runtime.cpp), [observation](../s7observe/tests/observe_smoke.cpp), [rollback](../s7core/tests/step_rollback_smoke.cpp) |
| Numerical trials use a separate contract. | Trapezoid and Gauss–Legendre capture trial outputs, replay only the allowed derivative region and restore the captured values before exposing the boundary. The RC isolation test checks exact published `rhs = -x` and one increment per outer step for a disconnected stateful element in the same rate domain. The trapezoid fixture explicitly reaches the 64-iteration nonconvergence error with `h=1` and derivative `-4x`, preserves the initial publication and step count over two failed attempts, and separately checks a recoverable failure against the accepted endpoint. The Gauss–Legendre tests check failed solves and retry with a held input. [Runtime](../s7core/src/runtime.cpp), [trapezoid fixture](../s7core/tests/trapezoid_smoke.cpp), [coupled fixture](../s7core/tests/coupled_integration_smoke.cpp) |

Scalar self-feedback binds directly to the producer's output storage, which
can also be the element's own storage. The comments on `Element::step()`
now distinguish staging from publication and require reading an aliased
input before changing the output. The built-in Delay self-loop checks
three publications of its initial value. The inspected scalar memory
implementations read their inputs before overwriting affected outputs.
The same obligation applies to plugins. [Element contract](../s7core/include/s7/element.hpp),
[delay and integrators](../s7core/include/s7/elements.hpp),
[state space](../s7core/src/state_space.cpp), [self-loop test](../s7core/tests/core_smoke.cpp)

Both A/B fixtures ran in the observed orders A then B and B then A. The
direct-memory fixture checked the actual peer reads. The arithmetic fixture
checked the values delivered to the production delays. All five publications
matched exactly in F64 at 1 kHz, including the fifth pair `(-4, 0)`.
All staged values matched, both traces repeated from a fresh compilation,
and interleaved runtimes retained independent state. The four held-input
steps of the acyclic graph produced the exact same three branch and join
values in both observed branch orders. The compiler rejected the invalid
join order and validation rejected a second driver.

The independent in-place recurrence first staged the wrong pair `(0, -1)`
at step 2 with A first and step 1 with B first. A disposable build separately
tested the real runtime by skipping the immediate restoration of the first
memory's scalar output in `NodeRuntime::step_domain`. Staging and the
per-element output ranges were kept intact. Both tests exited with failure
at the first predicted peer read.

| Observed order | First failing step in the disposable build | Peer read |
| --- | --- | --- |
| A then B | 2 | B read `0`, expected `1`. |
| B then A | 1 | A read `-1`, expected `0`. |

After restoration and rebuild, **12 passed, zero failures, zero skips**.
The restored runtime source matched the committed source byte for byte.
The observed traces, JUnit reports and disposable patch were kept locally.
These checks establish conformance for the exercised schedules and fixtures
within the stated execution and solver contracts.

Reproduce the selected headless regression suite from the repository root:

```sh
cmake -S s7l2 -B build-sf04 -G Ninja -DCMAKE_BUILD_TYPE=Release -DS7_BUILD_STUDIO=OFF
cmake --build build-sf04 --parallel 4 --target \
  s7core_local_conformance_smoke s7core_smoke s7core_array_memory_smoke \
  s7core_nested_flattening_smoke s7core_causal_order_smoke s7core_step_rollback_smoke \
  s7core_trapezoid_smoke s7core_coupled_integration_smoke s7core_integrators_smoke \
  s7core_sampling_state_space_smoke s7observe_smoke
ctest --test-dir build-sf04 --no-tests=error --output-on-failure \
  -R '^(s7core_(local_conformance_(ab|ba)|smoke|array_memory_smoke|nested_flattening_smoke|causal_order_smoke|step_rollback_smoke|trapezoid_smoke|coupled_integration_smoke|integrators_smoke|sampling_state_space_smoke)|s7observe_smoke)$'
```

## SF06 oscillator and RC numerical conformance

**SF06 complete.** Tested source
`64bae5b8d592bcf3317ce9be2f317745215f83ed` on 2026-12-21 in an isolated
Release build with Studio disabled. Fedora 45 x86-64, GCC 16.2.1,
CMake 4.3.0 and Ninja 1.13.2. The saved files matched the SHA-256 values
in the [SF05 prediction sheets](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md).
The oracles and acceptance budgets were committed in `27d6421` before
these runs. Codex ran and inspected the tests. The [independent review](#independent-review-record) reproduced these cases.

The harness loads each diagram into a fresh one-rate runtime and checks
each publication's step, nanosecond timestamp, finite F64 probes and
accepted solver residual. It samples from initialization through physical
$T=1\ \mathrm{s}$ with $n=k-1$, matches the two traces at the six common
physical times for each refinement pair, and evaluates the SF05 formulas
in 50-digit decimal arithmetic. The LC error uses the normalized
two-dimensional Euclidean norm and the RC error is absolute voltage in V.
The test checks both the pointwise discrete allowance $B_n$ and its sum
with the exact discretization gap against the continuous solution. It
records maximum and RMS errors from both comparisons.
[Test source](../s7tests/gauss_predictions_smoke.cpp),
[frozen budgets](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md#error-budgets-and-falsification)

| Fixture | Rate (Hz) | Discrete max | Discrete RMS | Continuous max | Continuous RMS | Max relative discrete |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| LC | 5 | $9.79\times10^{-17}$ | $6.33\times10^{-17}$ | $2.217\times10^{-6}$ | $1.342\times10^{-6}$ | $9.79\times10^{-17}$ |
| LC | 10 | $1.06\times10^{-16}$ | $6.55\times10^{-17}$ | $1.388\times10^{-7}$ | $8.212\times10^{-8}$ | $1.06\times10^{-16}$ |
| LC | 20 | $1.57\times10^{-16}$ | $1.19\times10^{-16}$ | $8.679\times10^{-9}$ | $5.073\times10^{-9}$ | $1.57\times10^{-16}$ |
| LC | 1000 | $1.54\times10^{-15}$ | $7.42\times10^{-16}$ | $2.84\times10^{-15}$ | $1.51\times10^{-15}$ | $1.54\times10^{-15}$ |
| RC | 5 | $5.96\times10^{-17}$ | $3.09\times10^{-17}$ | $8.195\times10^{-7}$ | $6.246\times10^{-7}$ | $8.89\times10^{-17}$ |
| RC | 10 | $4.91\times10^{-17}$ | $2.67\times10^{-17}$ | $5.112\times10^{-8}$ | $3.922\times10^{-8}$ | $9.89\times10^{-17}$ |
| RC | 20 | $2.27\times10^{-13}$ | $1.03\times10^{-13}$ | $3.194\times10^{-9}$ | $2.459\times10^{-9}$ | $6.16\times10^{-13}$ |
| RC | 1000 | $1.59\times10^{-15}$ | $9.32\times10^{-16}$ | $2.06\times10^{-15}$ | $1.31\times10^{-15}$ | $3.10\times10^{-15}$ |

| Rate (Hz) | LC endpoint $(x,y)$ | LC phase lag (rad) | LC max relative energy drift | RC endpoint (V) | RC effective time constant (s) |
| ---: | --- | ---: | ---: | ---: | ---: |
| 5 | $(0.540304171350,\ 0.841469786993)$ | $2.2169313\times10^{-6}$ | $1.15\times10^{-16}$ | 0.367880260629 | 1.000002227518 |
| 10 | $(0.540302422670,\ 0.841470909811)$ | $1.3880622\times10^{-7}$ | $1.70\times10^{-16}$ | 0.367879492296 | 1.000000138972 |
| 20 | $(0.540302313172,\ 0.841470980119)$ | $8.6792638\times10^{-9}$ | $3.10\times10^{-16}$ | 0.367879444365 | 1.000000008681 |
| 1000 | $(0.540302305868,\ 0.841470984808)$ | $2.843\times10^{-15}$ | $9.98\times10^{-16}$ | 0.367879441171 | 1.000000000000 |

RC voltage decreased at every evolved publication and stayed positive.
The observed derivative gave negative capacitor power at every sample,
with zero measured balance discrepancy in the normalized calculation.
At $T=1\ \mathrm{s}$ its power ranged from about $-0.13533589\ \mathrm W$
at 5 Hz to $-0.13533528\ \mathrm W$ at 1 kHz. All four effective time
constants lay within their voltage-derived intervals. The LC phase agreed
with the discrete rotation within $1.51\times10^{-15}\ \mathrm{rad}$
over all rates.

| Refinement | LC phase order | Predicted interval | RC voltage order | Predicted interval |
| --- | ---: | --- | ---: | --- |
| 5 to 10 Hz | 3.997420 | [3.997290, 3.997550] | 4.002574 | [4.002398, 4.002750] |
| 10 to 20 Hz | 3.999356 | [3.995240, 4.003483] | 4.000746 | [3.995054, 4.006254] |

The exact discrete-to-continuous gap accounts for the leading refinement
error. The observed discrete discrepancy includes iteration and roundoff,
whose separate allowances are in SF05. The maximum normalized accepted
residual was 0.940688 for RC at 20 Hz, and its state discrepancy remained
within the pointwise budget. At 1 kHz the SF05 discretization predictions
at one second are $1.389\times10^{-15}$ rad and $5.109\times10^{-16}$ V.
The measured discrete discrepancies are comparable in magnitude and the
tests use this rate for discrete conformance, signs and alignment.

Reversing the feedback sign in memory gave the first wrong LC state
at step 2, with $x=1.020066665923$ and relative energy drift 0.081072.
Reversing the RC sign gave $+1\ \mathrm W$ at the initial publication
and the first wrong voltage at step 2, $1.221402214022\ \mathrm V$.
The original state maps rejected both perturbations and the values agreed
with the independent growing-mode maps. The separate Euler and symplectic
regression reproduced the intended Euler amplitude growth (maximum
relative error $2.94\times10^{-12}$ against its own map) and bounded
symplectic amplitude of 0.99975–1.00025 over 50,000 steps.

From the repository root:

```sh
cmake -S s7l2 -B build-sf06 -G Ninja -DCMAKE_BUILD_TYPE=Release -DS7_BUILD_STUDIO=OFF
cmake --build build-sf06 --parallel 4 --target s7tests_gauss_predictions_smoke \
  s7tests_linear_examples_smoke s7tests_symplectic_oscillator_smoke \
  s7core_coupled_integration_smoke s7core_trapezoid_smoke
ctest --test-dir build-sf06 --no-tests=error --output-on-failure -V \
  -R '^(s7tests_(gauss_predictions|linear_examples|symplectic_oscillator)_smoke|s7core_(coupled_integration|trapezoid)_smoke)$'
```

**Five passed, zero failures, zero skips.** The detailed command output
and JUnit report were retained locally.

## SF07 saved diagram experiments and physical evidence

**SF07 complete.** Tested source
`06f755328bd03255f2a27ca5c227f3ef56dc1830` on 2026-12-22 in the isolated
SF06 build, with the same Release, Studio-disabled configuration.
The [SF05 hashes and ports](SCIENTIFIC_FOUNDATIONS_PREDICTIONS.md) identify
both fixtures. The test reads the saved outer period and duration, uses the
production schema loader and checks every publication with the same
independent maps and budgets as SF06.
[Test source](../s7tests/gauss_predictions_smoke.cpp)

Both profiles ran 10,000 steps at 1 kHz. The final model timestamp was
`10000000000` ns, with the published physical state at
`9999000000` ns. The LC fixture used initial state $(1,0)$, zero drive and
ports `eulerintegrator_1:0` and `eulerintegrator_2:0`. The RC fixture used
initial voltage 1 V, held source 0 V and ports `state:0`, `source:0` and
`derivative:0`. Both checked the source every step. The first 1,001 samples
and their normalized residuals matched fresh one-second runs bit for bit.
All four 1 kHz summary lines from the new short runs matched the retained
SF06 report exactly.

| Fixture | Final published state | Max / RMS discrete error | Max / RMS continuous error | Largest accepted normalized residual |
| --- | --- | --- | --- | ---: |
| LC, normalized Euclidean norm | $(-0.8396151305609,-0.5431817674896)$ | $3.43\times10^{-15}$ / $1.69\times10^{-15}$ | $1.26\times10^{-14}$ / $8.10\times10^{-15}$ | $8.39\times10^{-5}$ |
| RC, absolute voltage | $4.544535239978\times10^{-5}\ \mathrm V$ | $1.59\times10^{-15}$ / $3.15\times10^{-16}\ \mathrm V$ | $2.06\times10^{-15}$ / $4.93\times10^{-16}\ \mathrm V$ | $6.27\times10^{-5}$ |

The LC relative energy drift stayed within $5.89\times10^{-15}$ and the
maximum phase discrepancy from the discrete rotation was
$2.35\times10^{-15}$ rad. RC voltage decreased at every evolved
publication. Capacitor power stayed negative, reaching
$-2.06528\times10^{-9}$ W at the final sample, with zero measured normalized
power-balance discrepancy. The sign controls from SF06 reproduced.
They distinguish a wrong model from a kernel discrepancy because the
perturbed graphs agree with the independent growing-mode maps while
failing the unchanged model's oracles.

The [FN07 fixture](../education/labs/FN07-physical-analogy/fn07_physical_analogy.s7diagram)
(SHA-256 `cb67d1fec1d7f767a63815e9384367648e58972aeb52ad0bf026c890b9427037`)
compares a driven damped RLC circuit and a spring. Use time
$s=2t$ with natural frequency $2\ \mathrm{s^{-1}}$, position scales
$q_*=0.25\ \mathrm C$ and $x_*=0.25\ \mathrm m$, and rate scales
$2q_*=0.5\ \mathrm A$ and $2x_*=0.5\ \mathrm{m/s}$. Both normalized
systems start at rest and obey $u''+0.25u'+u=1$, with primes in $s$.
All paired forward-Euler outputs were exactly equal over the saved 100 Hz
run and within $10^{-10}$ of the discrete oracle. The largest dimensional
first-state errors against the ideal continuous trajectory were 0.00767479
and 0.00374709 at 100 and 200 Hz, respectively. Increasing circuit
resistance alone broke the match as predicted.
[FN07 derivation](../education/labs/FN07-physical-analogy/README.md),
[test](../s7tests/education_physics_smoke.cpp)

### Replay and measurement audit

For BR-A, two offline runs of `s7hw --run <capture.s7diagram> --replay-audio <stereo.json> --frames 11`
used the pinned graph and recording [listed under H8](#accepted-030-h8-evidence).
Validate the output against $y[n]=L[n-1]-R[n]/2$ with $L[-1]=0.25$.
All 11 indexed F32 results were exact, with zero playback frames and
byte-identical `processed.dat` exports, SHA-256
`8c7e4ea053133b27f95735d92970e8a351a2f079962137f38113fa770440c0d4`.
Both sessions started at frame zero in separate scratch directories.
The regression also tests partial reads and explicit faults.
[BR-A contract](HARDWARE_IO.md#h8-br-a--single-model-f32-capture-and-replay),
[test oracle](../s7hardware/tests/audio_capture_replay.py)

| Claim | Evidence and supported range | Physical accuracy status |
| --- | --- | --- |
| LC phase and energy, RC time constant and signed power | Numerical support for the stated ideal models, initial conditions and saved rates. The full runs use computed state and derivative probes. | Experimental accuracy unvalidated. An independent circuit comparison needs calibrated voltage and current, measured component values and parasitics, aligned release or switching time, and uncertainty in magnitude, phase and timing for the tested range. |
| BR-A deterministic stereo processing | The offline test covers the 11-frame synthetic sequence at 48 kHz. The retained BOMGE record reports 4,800 delivered F32 frames at 48 kHz, 38 transfers, exact replay parity and agreement with arithmetic on those same samples. The H8 table records its source base and local changes. | Analog amplitude, phase and absolute clock accuracy unvalidated. The BOMGE capture has unknown hardware timestamp and clock domain. The arithmetic check uses captured digital samples as its input. |
| BOMGE analog identity loopback | The retained `native-headroom128`, 64-frame block, 128-frame queue cases report marker offsets of 399–400 sample frames at nominal 48 kHz, or 8.3125–8.3333 ms, including the configured startup behavior. [Bench record](performance/bomge_audio_2026-12-14.json) | Supports that setup's reported sampled offsets. One sample represents about 20.83 µs at the nominal rate. A calibrated physical latency or gain claim would need an independent timebase, calibrated source and acquisition, channel gain and skew, alignment to analog launch and arrival and an uncertainty budget at the named levels and frequencies. |
| BR-S and BR-V accepted capture profiles | The [H8 record](#accepted-030-h8-evidence) pins the recorded revisions and limits for the named C32 receiver and packed-frame cases. It covers the reported FIR/sample checks and the grayscale conversion of captured codes. | RF amplitude, absolute sample timing, scene luminance and display latency remain unvalidated. Those claims need independent calibrated measurements of their respective inputs, outputs and latency boundaries. |

The retained H8 evidence applies to the preview profiles as accepted.
The numerical LC and RC claims and BR-A fixture replay can be reproduced
from repository inputs. The original BOMGE capture is represented in
the available record by its hash and measured summary. It differs from
the checked-in synthetic replay fixture.

Run the four selected tests from a configured headless build.

```sh
cmake --build build --parallel 4 --target s7tests_gauss_predictions_smoke s7tests_education_physics s7hw
ctest --test-dir build --no-tests=error --output-on-failure -V \
  -R '^(s7tests_(gauss_(predictions_smoke|saved_profiles)|education_physics)|s7hardware_audio_capture_replay)$'
```

**Four passed, zero failures, zero skips.** Detailed output, JUnit and
the two offline replay exports were retained locally.

## SF08 clean reproduction and review

Use the detached source at `06f755328bd03255f2a27ca5c227f3ef56dc1830`.
The [differential fixtures](SCIENTIFIC_FOUNDATIONS_DIFFERENTIAL.md) pin the
exact cases, per-observable approximate bounds, failure behavior and
first-divergence reporting for future compiler work.

**Author reproduction complete.** On 2026-12-22 the full headless suite
reported **228 passed, zero failures, zero skips** in 285.31 seconds.
The four new CTest cases since the SF00 baseline are the two A/B orders,
the Gauss refinement checks and the Gauss saved profiles. The full run
also covered nested bindings, rollback, numerical trial isolation and
the capture/replay regressions, including the audio, I/Q, video and
GStreamer SDK checks. The console log and JUnit report were retained
locally.

The author used Fedora 45 x86-64, GCC 16.2.1, CMake 4.3.0, Ninja 1.13.2
and Python 3.15.3. Build from the pinned checkout with the isolated
Python packages used in the [SF00 baseline](#sf00-baseline).

```sh
cmake -S s7l2 -B build-sf08 -G Ninja -DCMAKE_BUILD_TYPE=Release -DS7_BUILD_STUDIO=OFF
cmake --build build-sf08 --parallel 4 --target build-tests
sf08_python="$PWD/build-sf08/python"
sf08_site=$(PYTHONUSERBASE="$sf08_python" python3 -c 'import site; print(site.getusersitepackages())')
python3 -m pip install --no-cache-dir --target "$sf08_site" \
  h2==4.4.1 hpack==4.2.0 hyperframe==6.1.0
PYTHONUSERBASE="$sf08_python" PYTHONDONTWRITEBYTECODE=1 ctest --test-dir build-sf08 \
  --no-tests=error --output-on-failure --output-junit sf08.xml -j 2
```

The fresh build began at `f901acb`, then switched to the tested revision
and rebuilt the changed test before running CTest. Git reported a clean
tracked tree at the tested revision. The environment probe also saw
untracked logs, the isolated Python package directory and other
temporary run files in the scratch checkout. The direct clean reruns
reproduced all 28 SF07 Gauss refinement and saved-profile result lines
exactly. The clean BR-A export matched the SF07 SHA-256.

The author repeated the SF04 restoration mutation in a separate
disposable copy with the same pinned runtime and test sources. In A-then-B
order, B read 0 at step 2 where the oracle gives 1. In B-then-A order, A
read −1 at step 1 where the oracle gives 0. After restoring the original
source, both focused tests passed.

### Independent review record

**SF08 complete, 2026-12-22.** ChatGPT (Codex), in a separate review
session without authorship of the work, reviewed packet `adba9b7` and
tested clean detached source `06f755328bd03255f2a27ca5c227f3ef56dc1830`.
The [review report](SCIENTIFIC_FOUNDATIONS_SF08_REVIEW.md) includes the
[commands and independent calculations](SCIENTIFIC_FOUNDATIONS_SF08_REVIEW.md#reproduction-appendix).
The independent build used Debian 13 x86-64, GCC 15.3, Boost 1.83,
CMake 4.5.1, Ninja 1.13.2 and Python 3.12.16 in headless Release mode.

| Check | Independent result |
| --- | --- |
| Local proof | Confirmed for successful ordinary local steps under the stated initialization, schedule, visibility, ownership and flattening assumptions. Failure, coupled solves and distributed execution retain separate contracts. |
| Critical cases | 21 passed, 0 failed, 0 skipped before and after restoration. Both A/B orders, nested validation, rollback and trial isolation passed. The 228-test run above remains the author's result. |
| Disposable mutation | Suppressing only the first memory's immediate scalar restoration caused B to read 0 instead of 1 at AB step 2 and A to read −1 instead of 0 at BA step 1. Both tests passed after byte-for-byte source restoration and rebuild. |
| Independent maps and budgets | The 60-digit stage solve confirmed the signed maps and order intervals. LC phase and RC voltage refined at fourth order over 5, 10 and 20 Hz. At 1 kHz the predicted gaps are below the implementation allowance. |
| Saved runs and BR-A | Both 10,000-step profiles ended at physical sample 9,999 with model timestamp 10 s. All 28 summary lines repeated exactly across the two independent runs. Two file-only exports matched all 11 frames and the SF07 hash. |

**Disposition.** Both editorial findings are resolved. The
[uniqueness proof](../../doc/S7_Formal_Model.md#conditions-for-uniqueness-and-schedule-independence)
identifies the external inputs and current memory publications as its
starting values. The [revised LC example](../examples/2int_osc_gauss_v2.s7diagram)
labels the Scope channel `−i/I*` for normalized negative current.
The [pinned SF08 fixture](../examples/2int_osc_gauss.s7diagram) remains the
reference for the recorded test results and budgets.

## SF09 compiler entry assessment

**Maintainer decision — GO, 2026-12-22.** Oleksiy Lukin accepted the
[independent recommendation](SCIENTIFIC_FOUNDATIONS_SF08_REVIEW.md)
and approved starting [0.4.0 compiler development](RELEASE_0.4.0.md)
within the declared scope. This supersedes the provisional HOLD in
`adba9b7` after completion of SF08. The evidence applies to the pinned
reference above. Later runtime changes and generated code require their
own verification.

| Claims | Assessment |
| --- | --- |
| SF00 and SF01 | Baseline and applicability record available. Bounded execution progress, physical approximations and numerical convergence require their own hypotheses and evidence. |
| SF02 and SF03 | Formal model and conditional proof cover successful ordinary local transitions with fixed inputs, initialization, activation and arithmetic. A/B shows why stable publication matters. Coupled solves, retry and distributed behavior retain their stated profile boundaries. |
| SF04 | The tested C++ local schedules, nested paths, publication, observation and scoped failure cases conform to their checks. The restoration control detects the first predicted bad peer read in both orders. |
| SF05 and SF06 | The pinned analytical and discrete predictions are in place. The measured LC phase and RC voltage errors have fourth-order refinement at the three coarse rates. The 1 kHz checks cover discrete conformance, energy, power and time alignment. |
| SF07 and accepted H8 | Both full ideal-model runs and the offline BR-A replay passed. Historical measurements support the named preview profiles within their limits. Experimental LC, RC and analog-accuracy claims stay labeled unvalidated where independent measurements are missing. |
| SF08 | Independent critical-case reproduction and review complete. Both negative controls failed at the predicted reads. No blocking discrepancy remains. |

## Handoff

Use the [differential fixtures](SCIENTIFIC_FOUNDATIONS_DIFFERENTIAL.md)
for the compiler's supported subset. Check each implementation against
the independent oracles as well as against the other implementation.
Compiler equivalence and release qualification remain to be demonstrated.
The accepted H8 preview scope and physical accuracy limits remain unchanged.
