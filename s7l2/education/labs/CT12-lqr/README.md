# CT12 — What does a quadratic cost choose?

**60 minutes · advanced · prerequisites: [CT11](../CT11-pole-placement/README.md).**
Original discrete LQR experiment aligned with MIT 6.3100, Fall 2026, weeks 9–10
(readings checked 2026-11-30). Linux, Studio or headless C++; no hardware.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Outcomes.** You will (1) compute a discrete LQR gain from the Riccati
equation, (2) predict the optimal cost x₀ᵀPx₀ and measure it with an
accumulator in the graph, and (3) show that each gain is optimal only for its
own weighting.

## Model scope

The optimization is over the **discrete** model of CT11's motor
(exact ZOH, h = 0.1 s): x[n+1] = A x[n] + B u[n], x = (θ, ω), u[n] = −K x[n],
from x[0] = (1 rad, 0). The cost

```text
J = Σ_{n=0}^{∞} ( θ[n]² + R·u[n]² ),     Q = diag(1, 0)
```

counts only the samples: behavior between samples, actuator limits,
disturbances and model error are **outside** this optimization. The optimal
gain is K = (R + BᵀPB)⁻¹BᵀPA with P from the discrete algebraic Riccati
equation AᵀPA − P − AᵀPB(R + BᵀPB)⁻¹BᵀPA + Q = 0
(`scipy.linalg.solve_discrete_are`), and the minimum is J* = x₀ᵀPx₀ = P₁₁.

## Predict

| | R = 1 (`gentle`) | R = 0.01 (`aggressive`) |
| --- | --- | --- |
| K | (0.929499, 0.352130) | (7.013734, 1.486406) |
| closed-loop poles | 0.836830 ± 0.084104j, \|z\| = 0.841046 | 0.574239 ± 0.270190j, \|z\| = 0.634629 |
| first voltage −k₁ | −0.9295 V | −7.0137 V |
| Σθ² (rad²) | 6.284074 | 2.244996 |
| Σu² (V²) | 2.883557 | 58.716987 |
| J under its own R = P₁₁ | **9.167631** | **2.832166** |
| J under the other R | 6.312909 (R = 0.01) | 60.961982 (R = 1) |

Cheap voltage buys a faster, better-damped angle at about twenty times the
input energy. Each loop is cheapest only under its own R.

## Run and measure

Open [ct12_lqr.s7diagram](ct12_lqr.s7diagram), run **10 s at 10 Hz**. Each loop
has a `StateSpace` motor, gains `*_k1`, `*_k2`, a command Adder and the
running sums: `Multiply` squares θ and u, two `Accumulator`s add them
(y[n] = y[n−1] + x[n], so sample n holds the sum up to n), and `*_cost`
weights them by R. Read the last samples of `cost_scope`: the tails after
10 s are below 1e−12, so they equal P₁₁. Use the partial sums to compute the
cross costs in the table.

Edit: select `gentle_k1`, **F4**, 0.929499 → 2, save, reopen, rerun. The angle
settles faster, but `gentle_cost` ends at 14.40, above 9.1676: no gain beats
the Riccati gain on its own cost.

## Independent verification

The [reference](../../../s7tests/education_state_space_reference.hpp) solves the
Riccati equation by fixed-point iteration from P = Q (no scipy) and checks
P and K in the diagram and the [design fixture](../../../s7tests/fixtures/education_state_space_design.json)
within 1e−9. The [test](../../../s7tests/education_state_space_smoke.cpp)
compares every sample (1e−12 relative), checks the final running costs against
P₁₁, the cross costs against discrete Lyapunov sums, and that perturbing
either gain raises its own cost.

## Failure experiment

Set `aggressive_k2` to 0 (no speed feedback). Predict from the eigenvalues of
A − BK whether the loop still settles; the cost now has no optimality claim.

## Extension

Add speed to Q (Q = diag(1, q₂₂)) and redesign with the generator. Then put a
`Saturation` of ±2 V after the aggressive command: the cost is no longer the
quadratic optimum, and the unconstrained prediction is wrong.

## Limitations

The optimum belongs to this discrete model; no limits, noise or mismatch.

## Sources

MIT 6.3100 Fall 2026 calendar, [“Weighted Optimizaton and LQR”](https://introcontrol.mit.edu/_static/fall26/lectures/Weighted_Optimizaton_and_LQR.pdf)
(title spelled so on the calendar), [“LQR and Transfer Functions”](https://introcontrol.mit.edu/_static/fall26/lectures/LQR_and_Transfer_Functions.pdf)
and [“Using LQR”](https://introcontrol.mit.edu/_static/fall26/lectures/Using_LQR.pdf) (topic alignment).
Åström and Murray, *Feedback Systems*, 2nd ed., [chapter 7](http://www.cds.caltech.edu/~murray/books/AM08/pdf/fbs-statefbk_24Jul2020.pdf),
section 7.5 Linear Quadratic Regulators (with a discrete-time example).
[MIT 16.30 Fall 2010 lecture 18](https://ocw.mit.edu/courses/16-30-feedback-control-systems-fall-2010/pages/lecture-notes/)
(deterministic LQR; title checked). [scipy.linalg.solve_discrete_are](https://docs.scipy.org/doc/scipy/reference/generated/scipy.linalg.solve_discrete_are.html).
Original S7 experiment. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [CT11](../CT11-pole-placement/README.md). Next: [CT13](../CT13-state-observer/README.md).
[Return to the learning route](../../index.md).
