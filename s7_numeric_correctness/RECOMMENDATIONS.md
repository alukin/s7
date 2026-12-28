# S7 numerical improvement recommendations

The [0.3.1 release gates](../s7l2/docs/RELEASE_0.3.1.md) track implementation and qualification of these recommendations, including core-wide F128 coverage.

The [research conclusion](REPORT.md#conclusion) separates physical accuracy, correctness of a discrete update, and finite-precision solver failures. The following changes prioritize computational correctness and precision.

## 1. Improve Gauss stage acceptance and diagnostics

Treat residual accuracy and numerical stagnation as separate outcomes. Retain the current production rounding allowance while qualifying a stricter state-space acceptance check. Evaluate the stage residual at the accepted iterate and report the component or coupled region that controls it. A small Newton correction or a failed line search can then be distinguished from a solve that met its accuracy target. Test candidate corrections and residual scaling in isolated builds before considering a default change.

**Acceptance evidence.** Reproduce the five matched-equation losses and the large-state stiff equilibrium. With both tolerances at 10⁻¹⁶ and the 16ε allowance, all five accuracy comparisons recovered and the stiff fixture retained its Padé endpoint within one F64 ULP. Reducing the allowance to 1ε beat direct RK4 at 640 Hz and failed the stiff fixture. Require a candidate to preserve the pendulum regime, reproduce the improved angle and phase bounds, and pass the stiff case and existing coupled-integration tests. Where a change affects trial or commit behavior, verify published state and retry after a rejected transition. [Stage-solve and floor evidence](rk4_comparison/LOSS_INVESTIGATION.md)

## 2. Distinguish trapezoid rounding cycles from failed contraction

Extend the trapezoid failure diagnostic to identify a repeated representable trial when two-cycle evidence is available. Keep the failure visible and retain rollback. For midpoint recovery, require a narrow componentwise cycle, recompute the original discrete residual at the midpoint, and apply the existing tolerance before accepting. The saved study separates that recovery from the ordinary discretization error that produces false pendulum rotations at a coarse rate.

**Acceptance evidence.** Keep the regression for the narrow cycle, one-ULP passing neighbor, wide cycle, and rollback on retry. Confirm the independently bounded midpoint of the minimal F64 fixture and test a genuinely noncontractive step. Recheck the real-arithmetic trapezoid trajectory against the analytic pendulum when claiming a physical-accuracy improvement. [Rounding-cycle regression and prototype](trapezoid_followup/README.md) · [Real-arithmetic trapezoid control](separatrix_followup/README.md)

## 3. Qualify precision by model, rate, and horizon

For numerical acceptance tests and documented examples, declare the physical observable and error budget first, then sweep integration rate against the analytic solution. Score every integration publication in the qualification run. Include an event or phase measure when the application depends on it, and include signed rotation counts for near-separatrix cases. Compare independently implemented identical updates before attributing a change to the runtime.

**Acceptance evidence.** Keep a coarse and refined rate grid, plus a high-rate harmonic control whose exact discrete update is known. Include the F64 upturn as a check on any claim of monotonic refinement. The validated rate is specific to the equations, observable, horizon, and arithmetic used in the test. [High-rate experiment](rk4_comparison/HIGH_RATE.md) · [Analytic references](ANALYTIC_REFERENCES.md)

## 4. Extend Gauss to F128 as a separate numerical feature

For an F128 Gauss implementation, carry the signal type through the entire coupled region, including state, rate-derived step, tableau coefficients, stage residuals, linear solve, and acceptance scaling. Preserve causal publication and rollback, and qualify F64 and F128 independently against the same exact discrete and analytic controls. Evaluate direct nonlinear operators such as `Trig` separately, with validation and staged derivative tests for each added operator.

**Acceptance evidence.** First reproduce the production F64 output and the existing type-rejection fixture. For the F128 implementation, retain full-width values through scoring and verify convergence on the oscillator, the stiff equilibrium, and both sides of the pendulum separatrix. The independent F128 controls demonstrate the value of this feature on the oscillator. They provide a numerical reference for qualifying the S7 implementation. [Arithmetic-width and type-boundary evidence](rk4_comparison/ARITHMETIC_WIDTH.md)
