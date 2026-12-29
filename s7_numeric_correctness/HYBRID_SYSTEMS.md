# Hybrid systems numerical correctness study

**Study plan · 28 December 2026**

The [H01 RC relaxation oscillator report](hybrid/README.md) records the
executed F64/F128 fixtures, the Gauss feedback validation limit and the
RK4 comparisons. The next planned fixture is the
[H02 PWM buck converter](#h02--pwm-buck-converter). See the
[numerical results index](../s7l2/docs/NUMERICAL_RESULTS_INDEX.md) for the
related step-input and release precision checks.

Implement and run H00–H06 in order. Start with H00 and H01. Budget up to five hours per work package and split longer runs at reproducible checkpoints. Leave a ledger with commands, revision, dirty state, environment, evidence paths, failures and the next runnable step. Keep work local unless the owner requests publication.

## Research question

Can an S7 graph compose continuous dynamics, switching logic and software state while preserving the intended causal sequence and achieving a specified physical accuracy? Test the hypothesis that the same execution model suffices across all five cases. Record where custom code, extra delay, manual partitioning or unavailable features limit that claim. An accuracy win against a particular integrator cannot establish an architectural advantage.

Read the applicable AGENTS.md files, [formal model](../doc/S7_Formal_Model.md), [architectural decisions](../doc/S7_Architectural_Decisions.md), [simulation model](../s7l2/docs/SIMULATION_MODEL.md) and [previous report](REPORT.md). Inspect existing elements, validation constraints and test helpers. Work under `s7_numeric_correctness/hybrid/`. Preserve C00–C06, production semantics and release scope. Use existing elements first. Isolate any necessary test-only controller or device model and expose its interfaces. Do not hide the complete experiment in one element. Retain unsupported configurations as findings.

## H00 · Freeze semantics and evidence before scoring

This follow-up has its own admission rule. Retain analytic solutions wherever available. For programs and switching logic, specify an independent executable reference and its limits. Never score agreement between two approximate solvers as proof of physical accuracy.

1. Freeze a machine-readable manifest for each case before inspecting S7 errors. Include equations, units, parameters, initial states, inputs, horizon, grids, clock phases, arithmetic, observables, numeric tolerances and falsifiable predictions. Include nominal and boundary fixtures. Justify thresholds from model scales and reference uncertainty. Version any later change and preserve baseline results.
2. Draw the signal graph and a short hand-worked transition table. Identify the inputs visible at step n, published state, guard evaluation, staged updates, commit and first visible output. Specify equality, hysteresis memory, simultaneous edges, initialization, latency, quantization and overflow where applicable. Make every feedback path causal. Treat `step()` as the state transition. Map indices to physical time explicitly for each model.
3. **Sampled contract.** Build a scalar reference independent of S7 scheduling and element code. Compare publications at the same indices. Require exact discrete states, event indices and bit streams for deterministic matched-arithmetic fixtures. Bound analog differences separately. At a divergence save the first conflicting guard, operands, state and nearby samples. Replay with identical guard inputs to distinguish logic errors from accumulated analog error. Flag unresolved threshold signs.
4. **Physical fidelity.** Independently propagate smooth segments analytically when possible and locate ideal events between samples where the device is asynchronous. Keep intentional digital clocking, holds and delays in the physical reference. Document derivations and cross-check with higher precision. Label unbounded numerical references empirical. Report sample timing error, propagation error and post-switch divergence separately. Never feed reference events back into a scored S7 run.
5. Test at least three refinement levels. Hold device clocks fixed while refining plant integration, then vary device rates separately. Include aligned and offset edges, exact ties and near-threshold perturbations. Repeat with equivalent declaration orders and fresh starts. Reject missing or duplicated publications. Inject a one-step delay and a wrong comparison operator on a tie fixture and demonstrate detection.

## H01 · RC relaxation oscillator with Schmitt trigger

Use a capacitor charging toward the selected rail with time constant RC. Switch from high to low at the upper threshold and back at the lower threshold. Retain mode inside the band. Start with rails 0 and 1, thresholds 1/3 and 2/3, capacitor at 1/3 and high drive. Include asymmetric thresholds and initial states on both boundaries.

For fixed drive U use x(t) = U + (x₀ − U) exp(−t/RC). Derive both crossing times and verify the symmetric ideal period 2 RC ln 2. Independently compute sampled switching using the declared publication latency. Score first edge, alternating mode sequence, period bias, accumulated phase, overshoot and chatter over at least 100 cycles. Include a grid too coarse to meet the timing target.

## H02 · PWM buck converter

Use an ideal synchronous buck in continuous conduction with an L-C output filter and resistive load. State the switch convention. Use L di/dt = u Vin − v and C dv/dt = i − v/R with u in {0,1}. Start at fixed duty, then change duty at a declared latch boundary. Include one narrow pulse and a nonintegral ratio of carrier period to plant step. Verify the assumed conduction regime.

Propagate each constant-switch interval with an independent affine matrix exponential. Compare ideal and realized edge schedules separately, including replay of measured edges for diagnosis. Score pulse widths, missed pulses, current and voltage extrema, mean output, ripple and energy balance over complete carrier periods. Account for stored energy during transients.

## H03 · First-order one-bit sigma-delta modulator

Define a normalized discrete loop with y[n] = +1 for x[n] ≥ 0 and −1 otherwise, then x[n+1] = x[n] + u[n] − y[n]. Verify the actual graph implements that indexing. Start at zero. Exercise zero, positive and negative rational DC, near-full-scale, overload and recovery, then a coherent sinusoid.

Use exact rational arithmetic on the DC fixtures. Check every bit and the finite-window identity sum(y) = sum(u) + x[0] − x[N] over N updates. Report bit density, boundedness, repeating patterns, recovery and in-band error with declared bandwidth and window. Distinguish deterministic tones from noise. Keep spectral claims separate from exact sequence checks.

## H04 · PLL with digital phase-frequency detector

Specify two edge-triggered latches, their common reset, charge pump, loop filter and phase-accumulating VCO. Freeze coincidence and reset rules, phase wrapping and detector latency. Test isolated leading, lagging, coincident and nearly coincident edges before closing the loop. Include initial frequency offsets of both signs, a frequency step and a cycle-slip fixture.

Construct an independent chronological edge list and latch state machine. For a capacitive filter and linear VCO, integrate constant pump current and the resulting frequency ramp analytically between events. Check UP/DOWN pulse areas, filter voltage, unwrapped phase, slips, acquisition time and loss of lock. Define lock by phase and frequency bounds sustained for a frozen interval. Flag unresolved multiple edges within one step and false lock.

## H05 · Microcontroller-controlled nonlinear plant

Use a sampled fixed-point PI controller driving a normalized tank with dh/dt = a u − b h², a,b positive, h initially nonnegative and 0 ≤ u ≤ 1. Define ADC codes, signed widths, rounding, saturation, anti-windup, timer, command queue and zero-order hold. Include a one-control-period computation delay. Exercise setpoint steps, saturation and recovery, ADC ties and a deterministic missed update.

Write an independent integer controller and hand-check a short trace of registers and output codes. Derive the exact held-input plant flow for zero and positive drive, including equilibrium and starts above equilibrium. Score register and command traces, update latency, nonnegativity, peak error, settling and limit cycles. Replay identical ADC codes through both controllers and identical commands through both plants before attributing closed-loop divergence.

## H06 · Comparison and handoff

- Deliver runnable headless fixtures, editable S7 diagrams where supported, independent references, manifests, automated assertions, compact traces, plots and a report with one reproduction command per case. Keep bulk output outside Git. Verify a clean rerun.
- Compare S7 with an independently coded hybrid implementation under identical device semantics. Where useful include fixed-step RK4 on smooth segments with explicit switching logic. Document how each implementation handles events, delays and controller state. Compare work and median stepping time at matched accuracy, excluding setup and trace I/O. Report failures and unmatched targets.
- For every case give separate verdicts for causal conformance and physical accuracy, with pass, fail, inconclusive or unsupported and supporting evidence. Report the first divergence and minimize unexpected failures. Preserve failing fixtures before proposing fixes. A deliberately coarse negative control passes the harness only when its predicted defect is detected.
- Summarize which cases used ordinary graph composition, which required custom elements, and which needed external machinery only for verification. State what the evidence supports about S7 and where the comparison remains undecided. Link the report from the study index when completed.
