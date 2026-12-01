# Education core — implementation manifest

Audit date: **2026-11-19**. Baseline: `96fe7b438ceeb9a206d404b4ae2a05943c89b21d`.
This is an implementation inventory, not release qualification. The
[release work plan](../docs/RELEASE_0.2.0_WORKPLAN.md) owns G1–G4 acceptance.

The maintainer revised the delivery approach on 2026-11-19: **design new
diagrams for the education collection**. Existing examples are engineering
references only. Each new canonical graph belongs beside its student guide
in `education/labs/<ID>-<slug>/`. Do not copy a graph once per course. Use existing elements, schema resources, production loaders and
test tools; no new runtime semantics are required by this manifest.

## Audit findings

The baseline contains **98 example diagrams**. Inspected JSON payloads include
the 13 linear, 10 control, five frequency-response, three spectrum, eight
time-frequency and seven signal-measurement examples. These have different
readiness and observer paths; filenames alone do not establish lab coverage.
SP06 added the first new education diagram. FN01–FN03 add three more,
bringing that batch's inventory to 102. FN04–FN06 and CT01–CT03 add six
more original graphs, for 108 diagrams. SP01/SP03 add two more original graphs, bringing the
source inventory to 110 diagrams. SP05/SP07 add two more, for
112 diagrams. SP08/SP09 add two more original graphs, for
114 diagrams. SP10 adds one, then SP11 adds one, for **116 diagrams**,
including 18 education labs. CT04/CT05 add two, for **118 diagrams**
and 20 education labs. CT06/CT07 add two, for **120 diagrams** and
22 education labs. CT08 adds one, for 121 diagrams and 23 education labs. SP14 adds the last named core
graph, bringing the source inventory to **122 diagrams / 24 education labs**.
The 24 later labs (2026-11-30) bring the collection to 48 education labs.
Development checks are recorded in EVIDENCE.md;
final release qualification remains open.

- `examples/linear/generate_diagrams.py` generates explicit RC/RLC/mechanical
  graphs. Saved linear models use forward Euler, Euler–Cromer or Gauss–Legendre;
  a file named `symplectic` does not establish a numerical advantage for RC.
- `tools/generate_control_examples.py` and `tools/generate_measurement_examples.py`
  generate control and measurement graphs. PI/PID and plants use embedded or
  registered schema elements; their definitions remain in
  `s7core/resources/schema_elements.s7library`, not special C++ controllers.
- `s7tests/linear_examples_smoke.cpp` checks continuous closed forms and
  timestep refinement; `control_examples_smoke.cpp` checks independent
  controller/plant recurrences, saturation and disturbance behavior;
  `measurement_examples_smoke.cpp` checks AM/filter recurrences and source
  formulas. These are reference implementations to inspect, not educational
  completion evidence for new saved graphs.
- `s7tests/diagram_harness.hpp` is a useful JSON/probe utility, but its
  `build_schema` is a test-side element loader. New SP06 execution uses
  `SchemaLibraryLoader::build_schema`, the production schema loader, followed
  by normal validation, compilation and `ObservationService` sampling.
- `s7studio/tests/spectrum_test.cpp` has direct-DFT checks;
  `time_frequency_test.cpp` checks coefficient normalization and viewer
  behavior. These feed synthetic observations to the analysis path; they
  do not independently qualify a new saved SP08/SP09/SP11 lab.
- `s7core/tests/convolution_smoke.cpp` tests frame-processing convolution.
  That API is not a graph-port FIR lab. SP06 instead exposes two delays,
  three gains and an adder in its new teaching graph.
- `s7studio/tests/gui/workflows_test.cpp` exercises production open/run/view
  paths. Its bundled-example matrix requires a documented duration for each
  new diagram. A dedicated SP06 workflow additionally edits a tap, saves,
  reopens and checks both runs against the written recurrences.
- Package scripts now preserve `examples/`, `education/` and `docs/` as
  sibling trees, with Python caches excluded. The Linux development bundle
  checks all 24 lessons after relocation, including Help navigation and
  save/reopen. The requested Linux viewer audit is complete (2026-11-20);
  native Windows, final candidate packaging and maintainer acceptance remain
  open. See the [current audit status](IMPLEMENTATION_PLAN.md#closing-reminder--viewer-audit)
  and [executed evidence](EVIDENCE.md).

## Source review

On 2026-11-19, the public [6.3000 Fall 2026 calendar](https://sigproc.mit.edu/fall26/),
[6.3100 Fall 2026 calendar](https://introcontrol.mit.edu/fall26/) and
[historical 6.003 reading list](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/pages/readings/)
were rechecked. Their published topic headings support the broad curriculum
alignment. Both current calendars remain tentative. Root-locus specifics,
window-function details and precise textbook passages need individual review
when writing those labs; a broad calendar heading is not an exact exercise
attribution. No textbook problem is claimed as reproduced here.

SP06 is an original illustration of the 6.3000 unit-sample/convolution and
frequency-response/filtering topics. Its equations are independently derived;
no assignment, figure or solution key is copied. FN01–FN03 illustrate
MIT 6.003 difference equations, block diagrams and modularity; their new
contracts and source ledger are recorded in their guides. FN04–FN06 and CT01–CT03 add scalar transfer/pole-map and physical-mode
contracts, with independent formulas and public MIT topic links. The other
24 non-core curriculum items have graphs (2026-11-30), studio-verified on Linux and frozen for 0.2.0 (2026-12-01); see
[Later labs](#later-labs-outside-the-24-lab-core). They are in the 0.2.0 target (maintainer, 2026-11-30).

## The 24 core labs

All paths in the reference column are under `examples/` and are **references,
not delivered lab diagrams**. Every row needs a new graph and student guide.
All 24 named core IDs (FN01–FN06, CT01–CT08, SP01/SP03, SP05–SP11 and SP14)
now have new saved graphs and guides. Their development checks do not imply
final candidate, package or platform qualification.

| ID | Engineering references inspected | New educational graph and reference work | Development status |
| --- | --- | --- | --- |
| FN01 | `frequency_response/delay.s7diagram` | [New unit-delay graph](labs/FN01-unit-delay/fn01_unit_delay.s7diagram), [guide](labs/FN01-unit-delay/README.md); closed-form samples, unstable gain and missing-memory rejection | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN02 | `linear/rc_charge_euler.s7diagram`, `rc_discharge_euler.s7diagram` | [New natural/forced graph](labs/FN02-natural-forced/fn02_natural_forced.s7diagram), [guide](labs/FN02-natural-forced/README.md); initial-state/input finite sums and wrong-area case | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN03 | Same RC references | [New decomposition graph](labs/FN03-initial-conditions/fn03_initial_conditions.s7diagram), [guide](labs/FN03-initial-conditions/README.md); input/state separation, missing state and added delay | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN04 | `frequency_response/gain.s7diagram`, `delay.s7diagram` | [New graph](labs/FN04-impulse-transfer/fn04_impulse_transfer.s7diagram), [guide](labs/FN04-impulse-transfer/README.md); independent formulas and declared limits/edits | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN05 | `linear/rc_charge_euler.s7diagram`, `2int_osc.s7diagram`; integrator docs/tests | [New graph](labs/FN05-integration-rules/fn05_integration_rules.s7diagram), [guide](labs/FN05-integration-rules/README.md); independent formulas and declared limits/edits | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN06 | Same integrator references | [New graph](labs/FN06-pole-maps/fn06_pole_maps.s7diagram), [guide](labs/FN06-pole-maps/README.md); independent formulas and declared limits/edits | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP01 | `spectrum/three_bin_tones.s7diagram` | [New graph](labs/SP01-fourier-synthesis/sp01_fourier_synthesis.s7diagram), [guide](labs/SP01-fourier-synthesis/README.md); independent sample/DFT checks, declared limits and viewer scaling | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP03 | `spectrum/off_bin_tone.s7diagram`; source tests | [New graph](labs/SP03-aliasing/sp03_aliasing.s7diagram), [guide](labs/SP03-aliasing/README.md); independent sample/DFT checks, declared limits and viewer scaling | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP05 | `frequency_response/rc.s7diagram`; convolution tests | [New graph](labs/SP05-convolution/sp05_convolution.s7diagram), [guide](labs/SP05-convolution/README.md); independent finite-sum/mode references and declared failure cases | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP06 | Delay/source primitives; convolution tests | [New three-tap FIR](labs/SP06-three-tap-fir/sp06_three_tap_fir.s7diagram); [guide](labs/SP06-three-tap-fir/README.md), direct convolution and complex H | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP07 | `frequency_response/rc.s7diagram`, `rlc.s7diagram` | [New graph](labs/SP07-filter-transfer/sp07_filter_transfer.s7diagram), [guide](labs/SP07-filter-transfer/README.md); independent finite-sum/mode references and declared failure cases | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP08 | `spectrum/off_bin_tone.s7diagram`, `two_tone_sum.s7diagram` | [New graph](labs/SP08-dft-leakage/sp08_dft_leakage.s7diagram), [guide](labs/SP08-dft-leakage/README.md); independent complex DFT/window sums and actual viewer normalization | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP09 | Spectrum references and `spectrum_test.cpp` | [New graph](labs/SP09-window-normalization/sp09_window_normalization.s7diagram), [guide](labs/SP09-window-normalization/README.md); independent complex DFT/window sums and actual viewer normalization | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP10 | `s7core/tests/convolution_smoke.cpp` | [New scalar graph](labs/SP10-circular-convolution/sp10_circular_convolution.s7diagram), [guide](labs/SP10-circular-convolution/README.md); direct/DFT sums plus recorded-input FIR/FFT and stream-tail checks | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP11 | `time_frequency/chirp.s7diagram`, `tone_bursts.s7diagram` | [New burst/chirp graph](labs/SP11-short-time-fourier/sp11_short_time_fourier.s7diagram), [guide](labs/SP11-short-time-fourier/README.md); independent complex STFT, window/hop coordinates, applied map/slice and import checks | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP14 | `signal_measurement/am_coherent_detection.s7diagram` | [New coherent-AM graph](labs/SP14-coherent-am/sp14_coherent_am.s7diagram), [guide](labs/SP14-coherent-am/README.md); independent sidebands/phase, finite-convolution states, calibrated spectra and quadrature/refinement cases | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT01 | `linear/rc_charge_euler.s7diagram`, `control/first_order_open_loop.s7diagram` | [New graph](labs/CT01-first-order/ct01_first_order.s7diagram), [guide](labs/CT01-first-order/README.md); independent formulas and declared limits/edits | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT02 | `linear/rlc_step_euler.s7diagram`, `mass_spring_damper_euler.s7diagram` | [New graph](labs/CT02-damped-modes/ct02_damped_modes.s7diagram), [guide](labs/CT02-damped-modes/README.md); independent formulas and declared limits/edits | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT03 | Linear/integrator references | [New graph](labs/CT03-sample-time/ct03_sample_time.s7diagram), [guide](labs/CT03-sample-time/README.md); independent formulas and declared limits/edits | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT04 | `control/first_order_{p,pi,pid}.s7diagram` | [New controller comparison](labs/CT04-controller-comparison/ct04_controller_comparison.s7diagram), [guide](labs/CT04-controller-comparison/README.md); independent P/PI/PID states, load rejection, zero-Kd and coarse-filter cases | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT05 | `control/first_order_pi.s7diagram`, `first_order_pi_no_aw.s7diagram` | [New windup comparison](labs/CT05-actuator-windup/ct05_actuator_windup.s7diagram), [guide](labs/CT05-actuator-windup/README.md); bounded command versus demand/state, recovery IAE and nested instance edit | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT06 | Frequency-response/control primitives | [New pole-motion graph](labs/CT06-closed-loop-poles/ct06_closed_loop_poles.s7diagram), [guide](labs/CT06-closed-loop-poles/README.md); analytic mode powers, gain sweep, marginal/growing cases | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT07 | Frequency-response observers and tests | [New margin graph](labs/CT07-stability-margins/ct07_stability_margins.s7diagram), [guide](labs/CT07-stability-margins/README.md); exact rational response, analytic crossovers and Bode/Nyquist points | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT08 | Control primitives and schema-backed controller definitions | [New compensator graph](labs/CT08-lead-lag/ct08_lead_lag.s7diagram), [guide](labs/CT08-lead-lag/README.md); reusable lead/lag, independent states/finite convolution/rational response, cancellation and wrong-sign checks | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |

FN05/FN06 require particular care: supplied-sample backward integration,
explicit algebraically reduced recurrences and coupled numerical stages are
different contracts. Do not add a general implicit solver to fill a teaching
row. SP10 resolves its recording workflow using scalar word builders and explicit
FIRs, then bridges recorded samples to the separate frame APIs in the test.
Availability of frame convolution alone is not counted as graph support.
CT08 now checks the compensator, nested plants and actual open-/closed-loop paths.

## Later labs (outside the 24-lab core)

The 24 remaining curriculum IDs have new graphs and guides (2026-11-30).
They are later-syllabus labs, in the 0.2.0 target since the maintainer's
decision of 2026-11-30. Their headless and Studio checks passed on 2026-11-30
(EVIDENCE.md, "Later labs"); after the maintainer's review they are
`studio-verified` on Linux and frozen for 0.2.0 (2026-12-01). SP15 and IN01–IN07 need the
s7noise plugin; IN02, IN08 and SP16 also need the out-of-tree s7spectral
plugin (CrossCorrelation, ArgMax, Conv2D, FFT2D); SP12 needs s7spectral and
s7wavelet. Evidence: `s7tests_education_physics`,
`s7tests_education_signals_later`, `s7tests_education_wavelet_stft`,
`s7tests_education_stochastic`, `s7tests_education_stochastic_xcorr`,
`s7tests_education_state_space`, `s7tests_education_estimation`,
`s7tests_education_estimation_spectral` and the matching
`s7studio_gui_education_*` tests.

| ID | Engineering references inspected | New educational graph and reference work | Development status |
| --- | --- | --- | --- |
| FN07 | Linear examples; `EulerIntegrator` | [New graph](labs/FN07-physical-analogy/fn07_physical_analogy.s7diagram), [guide](labs/FN07-physical-analogy/README.md); closed-form damped response in both unit systems, identical numbers | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN08 | Integrator docs; `SymplecticIntegrator`, `TrapezoidIntegrator` | [New graph](labs/FN08-energy-drift/fn08_energy_drift.s7diagram), [guide](labs/FN08-energy-drift/README.md); exact Euler growth (1+h²)ⁿ, trapezoid invariant, symplectic band | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN09 | `Delay`, `Gain`, `Adder`; algebraic-loop validation | [New graph](labs/FN09-causal-memory/fn09_causal_memory.s7diagram), [guide](labs/FN09-causal-memory/README.md); exact recurrences, one-sample shift, rejected loop without memory | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| FN10 | Linear examples; `Delay`/`Gain` recurrence, `EulerIntegrator` | [New graph](labs/FN10-continuous-discrete/fn10_continuous_discrete.s7diagram), [guide](labs/FN10-continuous-discrete/README.md); geometric-sum closed forms, continuous RC response, error ratios over three rates | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP02 | `signal_measurement/` references; `AnalogOscillator`, `Multiply` | [New graph](labs/SP02-beats-phase/sp02_beats_phase.s7diagram), [guide](labs/SP02-beats-phase/README.md); sum-to-product identity, beat envelope and phase edit | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP04 | Sample-rate model; new `Quantizer`, `SampleHold` | [New graph](labs/SP04-quantization-hold/sp04_quantization_hold.s7diagram), [guide](labs/SP04-quantization-hold/README.md); exact quantization levels, error bounds, SQNR | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP12 | `time_frequency/` references; s7spectral + s7wavelet plugins | [New graph](labs/SP12-wavelet-stft/sp12_wavelet_stft.s7diagram), [guide](labs/SP12-wavelet-stft/README.md); independent Morlet/Fourier coefficients and support | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP13 | `time_frequency/` references; `ChirpGenerator`, `Biquad` | [New graph](labs/SP13-chirp-resonance/sp13_chirp_resonance.s7diagram), [guide](labs/SP13-chirp-resonance/README.md); cookbook band-pass response along the chirp, envelope bounds | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP15 | s7noise; `PRBSGenerator` | [New graph](labs/SP15-noise-correlation/sp15_noise_correlation.s7diagram), [guide](labs/SP15-noise-correlation/README.md); PRBS period/mean, seeded statistics, lag-1 correlation bounds | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| SP16 | s7spectral `Conv2D`, `FFT2D`; `TestPatternFrame` | [New graph](labs/SP16-image-filtering/sp16_image_filtering.s7diagram), [guide](labs/SP16-image-filtering/README.md); static synthetic 32×32 frame, direct 2D convolution and DFT; no camera | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN01 | s7noise; `Accumulator` | [New graph](labs/IN01-ensemble-statistics/in01_ensemble_statistics.s7diagram), [guide](labs/IN01-ensemble-statistics/README.md); theoretical moments, multi-seed confidence intervals | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN02 | s7noise; s7spectral `CrossCorrelation`, `ArgMax` | [New graph](labs/IN02-correlation-delay/in02_correlation_delay.s7diagram), [guide](labs/IN02-correlation-delay/README.md); direct finite-sample correlation, lag convention | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN03 | s7noise; spectrum references, Studio spectrum viewer | [New graph](labs/IN03-power-spectral-density/in03_power_spectral_density.s7diagram), [guide](labs/IN03-power-spectral-density/README.md); independent periodogram/Welch PSD and power normalization | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN04 | s7noise; `FirFilter` | [New graph](labs/IN04-random-lti/in04_random_lti.s7diagram), [guide](labs/IN04-random-lti/README.md); FIR output power/covariance relation, Monte Carlo envelope | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN05 | s7noise; `FirFilter`, `Comparator` | [New graph](labs/IN05-matched-filter/in05_matched_filter.s7diagram), [guide](labs/IN05-matched-filter/README.md); correlation detector, Q-function false-alarm and detection rates | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN06 | s7noise; `FirFilter` | [New graph](labs/IN06-wiener-filter/in06_wiener_filter.s7diagram), [guide](labs/IN06-wiener-filter/README.md); 8-tap FIR Wiener from offline normal equations, multi-seed MSE/orthogonality | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN07 | s7noise; new `KalmanFilter` | [New graph](labs/IN07-kalman-filter/in07_kalman_filter.s7diagram), [guide](labs/IN07-kalman-filter/README.md); exact Riccati/Kalman recurrences, multi-seed error variance incl. mismatched R | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| IN08 | s7noise; s7spectral `CrossCorrelation`, `ArgMax` | [New graph](labs/IN08-time-delay/in08_time_delay.s7diagram), [guide](labs/IN08-time-delay/README.md); synthetic single-node delays, clock-offset stress; no distributed timing claim | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT09 | `PRBSGenerator` (docs/SIGNAL_SOURCES.md); new `StateSpace` | [New identification graph](labs/CT09-identification/ct09_identification.s7diagram), [guide](labs/CT09-identification/README.md); least-squares fit of recorded samples, conditioning, rank-1 record at rest | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT10 | Linear examples; new `StateSpace` | [New modal graph](labs/CT10-state-space-modes/ct10_state_space_modes.s7diagram), [guide](labs/CT10-state-space-modes/README.md); explicit [A\|B] network = StateSpace = modal superposition; Euler-matrix failure | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT11 | Control primitives; `StateSpace` | [New pole-placement graph](labs/CT11-pole-placement/ct11_pole_placement.s7diagram), [guide](labs/CT11-pole-placement/README.md); Ackermann vs place_poles, uncontrollable twin tanks | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT12 | `StateSpace`, `Accumulator` | [New LQR graph](labs/CT12-lqr/ct12_lqr.s7diagram), [guide](labs/CT12-lqr/README.md); Riccati iteration vs solve_discrete_are, measured cost = x0ᵀPx0, cross-weight costs | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT13 | `StateSpace` observers | [New observer graph](labs/CT13-state-observer/ct13_state_observer.s7diagram), [guide](labs/CT13-state-observer/README.md); dual Ackermann, (A−LC)ⁿ errors, steady ripple response, unobservable angle | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |
| CT14 | `StateSpace`, `SampleHold`, `PulseGenerator` | [New robustness graph](labs/CT14-robustness/ct14_robustness.s7diagram), [guide](labs/CT14-robustness/README.md); Jury gain bound, interval bound, 100 Hz plant = CT11 at clock instants, design-rate refusal | studio-verified (Linux), frozen for 0.2.0; evidence in EVIDENCE.md |

## Delivery order

1. **SP06 first:** a complete small new graph, independent oracle, negative
   case and Studio workflow; it establishes the local candidate for G2.
2. **FN01–FN03:** new discrete-state foundations with exact startup semantics.
3. **FN04–FN06 with CT01–CT03:** distinct new teaching graphs for transfer,
   numerical-method and plant lessons; shared reference utilities only where
   they do not erase mathematical distinctions.
4. **SP01/SP03, then SP05/SP07:** synthesis, sampling and LTI prerequisites.
5. **SP08–SP11:** saved-graph capture → independently checked analysis;
   SP10's scalar recording/frame-API workflow is resolved below the lab table.
6. **CT04–CT08 and SP14:** small controller/measurement batches with their
   own negative cases. Coordinate G2 only after local SP06 acceptance.

Each batch needs focused tests, student instructions, Studio evidence and
eventual installed-package checks. The named core implementation set is complete with development checks.
Source/candidate review, package navigation and final-candidate qualification are open;
no core ID was removed or replaced.
