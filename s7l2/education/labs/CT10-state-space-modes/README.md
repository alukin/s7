# CT10 — Two temperatures, two modes

**45 minutes · intermediate · prerequisites: [CT02](../CT02-damped-modes/README.md), [FN10](../FN10-continuous-discrete/README.md).**
Original state-space experiment aligned with MIT 6.3100, Fall 2026, week 3
(readings checked 2026-11-30). Linux, Studio or headless C++; no hardware.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Outcomes.** You will (1) read the matrices A and B as the weights of an
explicit block network, (2) compute eigenvalues and eigenvectors and predict
the two modes, and (3) verify that the response is the superposition of the
modes, sample by sample.

## The physical plant

Two equal thermal masses (heat capacity 1 J/K each) exchange heat through
1 W/K and each loses 0.1 W/K to the room. A heater supplies u = 0.5 W to mass 1.
Temperatures T1, T2 are in K above ambient:

```text
T1' = −1.1 T1 + 1.0 T2 + u,     T2' = 1.0 T1 − 1.1 T2,     T(0) = (2, 0) K
A_c = [[−1.1, 1], [1, −1.1]],   B_c = (1, 0)
```

A_c has eigenvectors v₁ = (1, 1) (both masses together) and v₂ = (1, −1)
(their difference) with eigenvalues −0.1 and −2.1 per second. The heater is
constant, so the exact ZOH model at h = 0.1 s is

| | value |
| --- | --- |
| A = e^(A_c h) | [[0.900317, 0.0897328], [0.0897328, 0.900317]] |
| B | (0.0948498, 0.00465184) |
| λ₁ = e^(−0.1 h), λ₂ = e^(−2.1 h) | 0.990050, 0.810584 |
| modal inputs β = V⁻¹B | 0.0497508, 0.0450990 |
| modal start q(0) = V⁻¹T(0) | (1, 1) K |

## Three realizations in one graph

1. **Explicit network:** Delays `T1`, `T2` hold the state; Adders `next_T1`,
   `next_T2` have weights equal to the rows of [A | B]. Open one with F4.
2. **`block`:** one `StateSpace` element with the same A, B, C = I
   (`design_rate_hz` 10). It is causal memory: it publishes T[n] first.
3. **Modes:** two independent first-order recurrences
   q_i[n+1] = λ_i q_i[n] + β_i u, recombined by the eigenvectors:
   T2 = q₁ − q₂ (`modal_T2`); `residual` = T2 − modal_T2.

## Predict

q₁[n] = 2.5 − 1.5 λ₁ⁿ and q₂[n] = 0.119 + 0.881 λ₂ⁿ (K). The difference
decays twenty-one times faster than the common mode. Final values
T1 → 2.619 K, T2 → 2.381 K (40 s leaves e^(−4) ≈ 1.8 % of the slow mode).
The residual is zero to rounding.

## Run and measure

Open [ct10_state_space_modes.s7diagram](ct10_state_space_modes.s7diagram),
run **40 s at 10 Hz** (400 samples). In `temperature_scope` the network and
the block coincide. In `mode_scope` compare `common`, `difference`,
`modal_T2` and `residual`. After 3 s (n = 30) the fast mode has fallen to
λ₂³⁰ = 0.0018 of its start; the slow one is still at 0.74.

Edit: select `heater`, **F4**, value 0.5 → 1, rerun. Every steady value
doubles; the residual stays zero.

## Independent verification

The [reference](../../../s7tests/education_state_space_reference.hpp) builds A, B,
λ and β in closed form from the eigen-decomposition of A_c (no matrix
exponential library) and checks the scipy values in the diagram and the
[design fixture](../../../s7tests/fixtures/education_state_space_design.json)
within 1e−12. The [test](../../../s7tests/education_state_space_smoke.cpp)
compares every recorded sample of every element with the recurrences and with
the closed form q_i[n] = λ_iⁿ q_i(0) + β_i u (1 − λ_iⁿ)/(1 − λ_i), then runs
the two variations below.

## Failure experiment

Replace the network weights with the forward-Euler matrix I + hA_c:
`next_T1` [0.89, 0.1, 0.1], `next_T2` [0.1, 0.89, 0]. Its eigenvalues are
0.99 and 0.79, not 0.990050 and 0.810584: the residual is no longer zero and
the network drifts away from the block. An approximate discretization has the
right eigenvectors here but the wrong modes.

## Extension

Excite one eigenvector only: heater 0; `T1`, `T2` and the block start at
(1, 1) K; `common` starts at 1 and `difference` at 0. T1 = T2 = λ₁ⁿ: the fast
mode never appears. Which initial state excites only the fast mode?

## Limitations

Lumped two-mass model; the eigenvectors are this simple only because the
masses and losses are equal. Discrete matrices are fixed to h = 0.1 s.

## Sources

[MIT 6.3100 Fall 2026, “Second Order Systems, Matrix Powers and Evalues”](https://introcontrol.mit.edu/_static/fall26/lectures/Second_Order_Systems_Matrix_Powers_and_Evalues.pdf)
(week 3 calendar; topic alignment). K. J. Åström and R. M. Murray,
*Feedback Systems*, 2nd ed., [chapter 6, Linear Systems](http://www.cds.caltech.edu/~murray/books/AM08/pdf/fbs-linsys_24Jul2020.pdf)
(the matrix exponential; free online by permission of Princeton University
Press). ZOH: [scipy.signal.cont2discrete](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.cont2discrete.html).
Original S7 experiment; no MIT problem reproduced. Diagram/generator:
CC0-1.0; guide: CC-BY-4.0.

Previous: [CT09](../CT09-identification/README.md). Next: [CT11](../CT11-pole-placement/README.md).
[Return to the learning route](../../index.md).
