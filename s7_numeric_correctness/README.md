# S7 nonlinear systems comparison

**Completed study** · [Findings and reproducibility](REPORT.md) · [S7 improvement recommendations](RECOMMENDATIONS.md)

**Hybrid study** · [Plan and remaining cases](HYBRID_SYSTEMS.md) · [RC relaxation oscillator results](hybrid/README.md)

[Numerical results index](../s7l2/docs/NUMERICAL_RESULTS_INDEX.md) links the 0.3.1 precision rerun, step tests and hybrid evidence.

Research plan and executable Codex assignment · 27 December 2026
Repository [alukin/s7](https://github.com/alukin/s7) · Pilot revision `b76d6cf2aef5f7fd77c76fe1be03b28e0e0c13dc`

## Mandate for Codex

Work in the S7 checkout. Execute this plan, including experiments, reproducible figures, runnable examples and fault investigations. Start with C00–C02. Continue in order while time permits. Each work package targets one session of at most five hours. At boundaries leave a short progress ledger with exact commands, evidence paths, open failures and the next runnable task. Resume from evidence instead of assuming prior success. Keep the work local unless the owner requests publication.

Read both AGENTS.md files and applicable nested instructions, README files, doc/S7_Formal_Model.md, doc/S7_Numerical_Modeling_Test_Plan.md and the current architecture decisions. Under s7l2 read docs/{SIMULATION_MODEL,COUPLED_INTEGRATION,TRAPEZOID_INTEGRATION,NUMERICAL_VALIDATION_MATRIX}.md and the scientific foundations predictions, review and evidence. Inspect existing cases before changing anything. Preserve unrelated work. Present a short plan, then implement without waiting for routine review.

Use the current checkout for primary results. Record HEAD and dirty state. For pilot discrepancies use a separate clean worktree at the pilot revision when available. The earlier S7-pendulum.zip is optional context. Rebuild the experiment independently. Never tune thresholds to reproduce the pilot. Keep production semantics and release scope intact. Produce diagnosis, minimal reproductions and test proposals for defects. Keep fixes separate from measurement and retain the failing baseline.

## Research workspace

Use `s7_numeric_correctness/` at the repository root. Keep this README as the Codex assignment. Place manifests, independent reference code, runners, diagrams, figures, reports and the limitations register under this directory. Reuse S7 build targets and test helpers. Resolve paths explicitly from the repository root. Keep the existing example collection unchanged. Keep generated bulk output out of Git. The assignment itself establishes no benchmark result.

## Admission rule for every research case

Use only nonlinear systems with an analytic solution for the exact equations, parameters, initial conditions and time interval tested. Closed forms using standard special functions qualify. Include a short derivation, domain, branch choices, initial-value check and substitution into the ODE. Evaluate the exact solution independently of all steppers using high precision, increase precision to establish an error budget and cross-check with a second implementation. Compare to the exact solution at every scored publication. Never substitute a refined numerical trajectory, energy alone, or qualitative behavior for the analytic solution. Linear and A/B fixtures are harness checks only. Exclude generic Van der Pol, Lorenz and switched thermal simulations from the research matrix. Do not expand the suite with unsolved user models.

## Evidence standard for accuracy claims

Every time stepper, including RK4, is under test. The analytic solution defines truth for the stated mathematical problem. Software evaluating that solution still has numerical error. Independent solvers can cross-check the harness but cannot decide which result is correct.

Score each method against the analytic reference independently. Report pointwise absolute error, its accumulation over time, amplitude and phase errors, invariant or balance defects, and changes of dynamical regime. Explain inapplicable metrics. Use absolute errors near zeros. Report the worst sample and its time. Separate a correct discrete transition from its accuracy as an approximation of the ODE.

### Certified comparisons

For headline results, disputed rankings, apparent regime changes and cases close to tolerance, require validated interval or ball arithmetic with outward rounding. Implement the first certificate in C00 on an exactly solvable nonlinear case such as C05. For each case do the following.

1. Freeze the measured quantity, norm, units, horizon, grid, target and comparison budget before running. Retain exact binary floating-point inputs and outputs, or lossless round-trip encodings. Specify whether time means an exact rational grid or the represented step. Separate uncertainty in nominal physical parameters from rounding in the realized initial state.
2. Enclose the full analytic expression, including special functions, period reduction, branch selection and time conversion, using a validated library. Record backend, version, precision, rounding guarantees and interval endpoints. For a represented initial condition near the separatrix, enclose its energy relative to the threshold first. Increase precision or subdivide if branch selection is ambiguous. Check identities and initial values. Agreement at two ordinary precisions alone gives no certificate.
3. For a stored scalar result y and reference enclosure [L,U], bound the absolute error by [max(0,L−y,y−U), max(|y−L|,|y−U|)] with directed rounding. For the maximum sampled error take the maxima of the lower and upper endpoints separately. Certify every contributing sample or bound the unexamined remainder. A certified value at a peak selected by a floating-point scan alone cannot certify the global maximum.
4. Declare A more accurate than B for a named metric only when A's upper error bound is strictly below B's lower bound. For a tolerance τ, pass if upper ≤ τ and fail if lower > τ. Otherwise refine within a declared budget and label unresolved overlaps **inconclusive**. A tie requires a predefined equivalence margin and evidence that the difference lies within it. Do not divide by a bound containing zero.
5. Enclose derived observables separately. Guard phase unwrapping, zero crossings, event counts and interpolation. A sampled maximum only covers sampled points. A claim about the entire interval needs validated between-sample bounds. Distinguish a wrong sampled regime from an unresolved crossing. Preserve failed and unsupported cases without assigning finite error scores.
6. Publish a machine-readable certificate and a replay command for each certified claim. Verify the checker on zero error, inside/outside enclosures, touching bounds, overlapping rankings, near-zero denominators and incorrect branch choices. If a validated evaluation is unavailable, label the result **empirical** and explain the missing guarantee. Keep empirical and certified results visibly distinct in tables and figures.

The certificate concerns the recorded outputs for the stated inputs. It does not prove correctness for other builds, all parameter values or a physical device. Timing comparisons need their own uncertainty analysis.

## Questions and decision rule

1. Does the deployed graph execute its specified discrete transition correctly?
2. Does that transition reproduce the intended physical observables in a stated operating range?
3. What does it cost to reach a specified accuracy? Is any difference due to the graph runtime, numerical method, representation, precision, or sampling convention?

Use three distinct controls. Compare S7 with an independent scalar implementation of the SAME discrete update, then compare methods on the SAME equations, then compare representations with the SAME method. Compare all against an independent physical reference. A successful Gauss run alone supports no general claim about causal computing. If a matched method outside S7 gives the same result, credit the method and representation. Include ties and losses. Treat the reported Simulink discrepancy as an unverified lead.

## C00 · Measurement contract and baseline

- Reuse s7tests/diagram_harness.hpp, nonlinear_pendulum_cases.hpp, gauss_predictions_smoke.cpp and numerical_integration_research.* where applicable. Inspect tools/collect_numerical_baseline.py, plot_numerical_integration_phase3.py and numerical_feedback_research.py. A separate Python graph is never evidence of S7 execution.
- Build headless first. Run the existing relevant CTests before and after changes. Exercise actual saved diagrams through the production loader, compiler, NodeRuntime and ObservationService. Validate resolved rate, method, region membership, ports, state initialization and sample count. Store hashes of both original and resolved configurations. Execute saved defaults unmodified before parameter sweeps.
- Before each batch write a versioned manifest with predictions, units, grids, precision, reference uncertainty, pass criteria and rationale. Separate hard correctness assertions from empirical accuracy targets. Mark pilot cases exploratory. Reserve unpublished parameter combinations for confirmation. Do not retune after opening results.
- Use F64 initially. Record compiler, flags, CPU, versions, git diff identity, inputs, rate and seed if applicable. For causal memory sample n=0 is the first publication, after one step. Verify port-specific mappings. Preserve logical index, completed step, model timestamp and physical reference time separately. Log failures at the attempted transition as well as the last valid publication.
- Add one documented command each for quick CI, full headless sweep and figure regeneration from saved results. Use existing build conventions. Keep raw traces in an ignored output directory. Check in small manifests, summaries, reports and selected figures. Distinguish unsupported, failed solve, incomplete, nonfinite, wrong regime and numerical disagreement. Never count missing samples as zero error. A failed case must not suppress other cases.

**Exit** — Closed A/B publication fixture passes under both insertion orders. One exact linear control passes. A one-sample shift and a sign inversion both trigger the expected diagnostics. Repeating a clean run reproduces classifications and metrics within justified tolerances.

## C01 · Pendulum near the separatrix

Normalized time. Set q(0)=0, v(0)=sqrt(4+2δ), E=v²/2+1−cos(q). Integrate to 100 inclusive. Use δ=±10⁻⁵ and rates 5, 10, 20, 40, 80, 160 per model time unit. Confirm on δ=±10⁻³ and ±10⁻⁷ plus an ordinary libration starting at (1.5,0). Avoid using δ=0 as a binary classification test.

| Representation | S7 | Outside S7 |
|---|---|---|
| q′=v, v′=−sin(q) | Euler, Euler–Cromer, implicit trapezoid, Gauss if supported | Matched scalar recurrences, classical fixed RK4, independent two-stage Gauss |
| q′=v, v′=−s, s′=cv, c′=−sv with (s,c)=(0,1) | Two-stage Gauss, Euler and trapezoid where supported | Same Gauss tableau with independent stage solve, RK4 and matched recurrences |

Verify which derivative operators are supported on the tested revision. Record direct Trig rejection if applicable. Do not bypass validation. Keep RK4 and independent solvers in test code. Use explicit integrator networks in example files.

For k=v(0)/2 the reference for the bottom launch is 2 asin(k sn(t | k²)) below threshold and unwrapped 2 am(kt | 1/k²) above. Check modulus versus parameter conventions. Derive k from the actual rounded initial speed at high precision. Cross-check with independent high-precision integration or quadrature, including turn times. For the ordinary libration use k=sin(0.75), u=K(k²)−t, q=2 asin(k sn(u|k²)), v=−2k cn(u|k²). For bottom launches v=2k cn(t|k²) below and v=2k dn(kt|1/k²) above. A continuous rotation branch can be obtained by reducing kt modulo 2K and restoring each increment of 2π in q. Bound reference error before interpreting convergence plateaus.

Measure max unwrapped angle error, velocity error, first reversal, signed crossings of odd multiples of π, completed rotations, and period separately. Count crossings from the trace and distinguish reversal from near-zero velocity. Plot energy using BOTH cos(q) and c, unit-circle defect, and hypot(s−sin(q),c−cos(q)). Small drift of v²/2+1−c and s²+c² can coexist with inaccurate angle. Check whether the extra q integration occupies a separate one-way region. Report solver residuals alongside invariant drift. Include independent Gauss on the original two equations to isolate representation effects.

**Exit** — Publish a complete method × representation × rate matrix, including failed rows. Explain or bound every qualitative discrepancy. Show the coarsest tested grid meeting the declared phase and regime criteria, with any nonmonotonic exceptions.

## C02 · Investigate the unexpected trapezoid failure first

Pilot lead only. Direct pendulum, δ=−10⁻⁵, h=0.1, default implicit trapezoid, 859 publications returned before an exception after 64 iterations. Reproduce from initialization. Check nearby rates, adjacent representable initial velocities, and both state declaration orders. Save the exact failing base state in hexadecimal plus the smallest saved diagram and command that reproduce it.

For f(q,v)=(v,−sin q), the simultaneous correction map z ↦ z₀+h(f(z₀)+f(z))/2 is Lipschitz with constant at most 0.05 in the infinity norm in real arithmetic. Generic lack of contraction is therefore an inadequate explanation here. Replay the actual operation order and inspect the last eight iterations, per-component candidate bits, ULP changes, scale, tolerance, correction residual, derivative inputs and snapshot restoration. Test rounding cycles, cancellation near zero, and different grouping of additions. Compare an independent F64 replay, a high-precision fixed point and an independent root solve. Verify failure visibility and rollback against the documented contract. Do not silently relax tolerances or retry with a smaller step.

**Exit** — Classify as confirmed implementation defect, documented solver limitation, specification gap, setup error or unresolved. Give the earliest divergence and decisive evidence. If absent on current HEAD, retest the pilot and isolate changes where feasible. Preserve a regression fixture for confirmed problems.

## C03 · Stuart–Landau oscillator with exact amplitude and phase

Use a nonlinear oscillator with sustained oscillation and explicit gain and loss. Let R=x²+y². Set x′=(a−bR)x−ωy and y′=ωx+(a−bR)y. Choose a,b>0, ω=2π, b=a and (x₀,y₀)=(r₀,0) for r₀=0.125,1,2. Use a=0.25, 2, 8 and rates 10,20,40,80,160,320 over 50 normalized units. Evaluate the reference using the actual stored coefficients including rounded ω.

Since R′=2aR−2bR² and phase derivative is ω, the exact solution is

    R(t) = (a/b) / (1 + (a/(b R₀) − 1) exp(−2at))
    x(t) = sqrt(R(t)) cos(ωt),   y(t) = sqrt(R(t)) sin(ωt)

Compare the explicit Cartesian S7 networks, independent matched recurrences, classical RK4 and independent Gauss. Include the exact cycle R₀=1 as a control. Score radius, phase, cycle count, transverse relaxation and first spurious overshoot. Flag unresolved phase increments and zero radius. Radius can look perfect while phase drifts.

For the normalized storage E=R/2, injection is aR and loss is bR². These are model quantities, without an assumed conversion to joules. For C=a/(bR₀)−1 the analytic integrated input is a/(2b) times log((exp(2at)+C)/(1+C)). Evaluate with stable logarithms. Integrated loss equals input minus ΔE. Report observer quadrature error on exact samples separately from simulation error. Keep energy diagnostics outside feedback.

**Exit** — Show inward and outward convergence, preservation or distortion of the exact cycle, and phase accuracy under equal cost. Include errors during relaxation and after saturation.

## C04 · Hardening Duffing oscillator with exact period

Use only the undamped, unforced case q′=v, v′=−αq−βq³ with (q₀,v₀)=(A,0), α=1, β=1 and A=0.25,1,4. Use rates 10,20,40,80,160,320 through t=200. The exact solution uses the elliptic parameter m rather than modulus k.

    Ω = sqrt(α+βA²),   m = βA²/(2Ω²)
    q(t) = A cn(Ωt|m),   v(t) = −AΩ sn(Ωt|m) dn(Ωt|m)
    T = 4K(m)/Ω,   E = v²/2 + αq²/2 + βq⁴/4

Verify by cn″=(2m−1)cn−2m cn³. Use products for the cubic term, allowing Gauss and RK4 to operate on the same two-state representation. Report max errors, phase drift at exact periods, zero-crossing times, amplitude and signed energy drift. Quantify event interpolation error with exact samples. Report samples per period as well as h. Compare equal-step and equal-cost results. Include a short and a long horizon since their rankings can differ.

**Exit** — Isolate how much of the pendulum result survives without a variable transformation. Test whether plausible energy masks phase error. Explain any failed implicit solve separately from truncation error.

## C05 · Logistic growth, a scalar diagnostic for numerical artifacts

Use x′=rx(1−x), r=1,4,16, x₀=1/8, 1, 2, rates 2,4,8,16,32,64,128 and t up to 16. For x₀>0 separate variables to obtain

    x(t) = 1 / (1 + (1/x₀−1) exp(−rt)).

The exact solution remains between x₀ and 1 and approaches 1 monotonically unless it starts there. Check the equilibrium exactly when representable. Report first nonphysical overshoot, loss of positivity, spurious oscillation, nonfinite value, solver rejection and max absolute error against rh. For explicit Euler verify x_next=x+rh x(1−x) independently. For implicit methods distinguish convergence to a different algebraic branch from a failed iteration. Preserve the first offending transition. Include matched RK4 and supported S7 methods.

**Exit** — A short graph and a numerical counterexample or bounded pass region per method. Show how a correct discrete update may still violate the continuous solution envelope.

### External replication

For the analytic cases only, if MATLAB or Simulink is available record version, solver, step limits, tolerances, sample rates and interpolation. Compare a matched discrete implementation and continuous solver separately. If unavailable, mark pending. Never label standalone RK4 as MATLAB results. Keep the reported user discrepancy outside this suite until its model and exact solution are established.

## C06 · Figures, cost and runnable examples

For the main pendulum, Duffing and Stuart–Landau cases compare equal h, equal work where measurable, and time to the same accuracy target. Use optimized builds, equivalent compiler options, warm-up and at least seven timed repetitions. Report median and spread. Separate compilation, stepping, observation and I/O. Compare native C++ kernels to native C++ kernels. Keep a consumed checksum. Report derivative evaluations, trial passes, Newton iterations and linear solves where available. Never invent inaccessible counts. Report runtime overhead via matched discrete controls. Exclude failed runs from speed rankings and retain them in coverage tables.

Produce six publication-quality figures with editable SVG and high-resolution PNG exports. Include a compact gallery with explanatory captions and links to underlying rows.

1. Pendulum phase portrait around the saddle with both branches and direction arrows.
2. Unwrapped angle and error versus time, marking the first wrong reversal.
3. Method-by-step regime map and error versus computational cost.
4. Lifted invariants, physical energy and angle consistency in aligned panels.
5. Stuart–Landau phase portrait, exact radial envelope, phase error and gain/loss balance.
6. Duffing period drift versus energy error. Add a logistic monotonicity map against rh.

Use a colorblind-safe palette, consistent method styling, distinguishable line patterns, readable units and labels at README width. Show gaps and failures explicitly. Never smooth away events or wrap a drifting angle. Inspect rendered figures for clipping and crowding. Regenerate from machine-readable results without rerunning simulation.

Create at least six Studio-ready diagrams in **s7_numeric_correctness/diagrams/**. Suggested stems follow. Use normal repository conventions for metadata and identifiers.

| Stem | What to inspect |
|---|---|
| pendulum_below | False rotations versus true libration |
| pendulum_above | Lost rotations and phase drift |
| pendulum_invariants | Lifted states and consistency with the angle |
| stuart_landau_cycle | Gain, loss, amplitude and phase |
| duffing_hardening | Frequency shift and energy drift |
| logistic_growth | False oscillations and positivity |

Use side-by-side independent S7 networks where practical. Keep known aborting configurations isolated in test fixtures so they do not stop working demonstrations. Provide external reference overlays in the gallery. Create diagrams/README.md with direct links to all saved diagrams and figures. Give exact rate, duration, initial state, viewer names, expected behavior, limitations and one suggested parameter change per diagram. Reuse s7l2/tools/diagram_layout.py where useful. Run the existing s7l2/tools/check_example_diagrams.py for the original collection. Add a separate check for the research directory including layout and index coverage, since the existing checker targets s7l2/examples. Execute every exact saved file headlessly with quantitative checks. Verify Studio load, run, observe and rerun when available. Report untested GUI actions explicitly.

## Known Numerical Limitations

Create `s7_numeric_correctness/KNOWN_NUMERICAL_LIMITATIONS.md` and link it from the research report and diagram gallery. Maintain it from the first reproduced issue. Include failures of S7 even if another integrator succeeds. Include verified limitations of independent baselines in a separate section. Mark the pending pilot failure as a lead until independently reproduced.

For every entry give a stable ID, revision, model and exact solution, valid parameter range tested, minimal diagram or fixture, one-command replay, expected outcome, observed outcome, first deviation, error bounds and evidence status. Include a nearby passing control where available. Distinguish runtime defects, solver limits, unsupported configurations, representation or sampling mistakes and unresolved causes. Give a verified mitigation or say none was verified. Link the corresponding regression test, plot and raw evidence manifest. Preserve the original failing revision after a fix. Never present a tested step size as a universal safety guarantee.

## Final acceptance and handoff

Deliver a comparison report, reusable runner, independent references, tests, gallery, saved diagrams, results manifest and defect register. Keep full sweeps opt-in and deterministic smoke checks small. Document dependencies and exact commands from a clean checkout. Verify that the quick suite catches an injected wrong sign, stale sample and deliberately incomplete trace. Rebuild the gallery from results in a fresh directory.

For each discrepancy report model, revision, diagram hash, parameters, first differing sample, observable, expected value and tolerance, observed value, suspected layer, evidence, alternative explanation tested, reproducer and suggested next action. Distinguish observed limitations from verified code bugs. Give repository paths and line numbers. Preserve failed experiments even when a later refinement succeeds.

End with a short table of where S7 wins, ties, loses or remains inconclusive, including the operating range and cost. State separately what can be attributed to execution semantics. If no independent advantage of causal execution is established, say so explicitly.
