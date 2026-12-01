# CT11 — Where can feedback put the poles?

**60 minutes · intermediate · prerequisites: [CT10](../CT10-state-space-modes/README.md), [CT06](../CT06-closed-loop-poles/README.md).**
Original state-feedback experiment aligned with MIT 6.3100, Fall 2026, week 8
(readings checked 2026-11-30). Linux, Studio or headless C++; no hardware.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Outcomes.** You will (1) test controllability with the rank of [B AB],
(2) predict the closed-loop poles of A − BK and their step response, and
(3) show that feedback cannot move the pole of an uncontrollable mode,
whatever the gains.

## Continuous plant, discrete model, sampled controller

Keep three things apart:

1. **Physical plant:** DC motor, angle θ (rad) and speed ω (rad/s),
   θ′ = ω, τ ω′ = −ω + K u with τ = 0.5 s, K = 2 rad/s per V.
2. **Discrete model:** the voltage is held for h = 0.1 s, so the exact ZOH
   model (`scipy.signal.cont2discrete`) is
   A = [[1, 0.0906346], [0, 0.818731]], B = (0.0187308, 0.362538).
   It is the `motor` `StateSpace` element (`design_rate_hz` 10).
3. **Sampled controller:** u[n] = k₁(r[n] − θ[n]) − k₂ ω[n], computed from
   the published state, applied over the next interval (Gains `k1`, `k2`).

**Controllability:** det [B AB] = −0.0131434 ≠ 0, rank 2. Desired continuous
poles s = −4 ± 4j (ζ = 0.707) map to z = e^(sh) = 0.617406 ± 0.261035j,
|z| = e^(−0.4) = 0.670320. `scipy.signal.place_poles` gives
**K = (5.917100, 1.304931)**, written into the Gains. The reference step is
1 rad at 0.5 s (n = 5); because the motor integrates, k₁ on the error gives
zero steady error.

## The uncontrollable twin tanks

Two identical tanks (τ = 1 s, levels in m) are filled by **one** pump with
equal weights: A = diag(p, p), B = (b, b), p = e^(−0.1) = 0.904837,
b = 0.0951626. [B AB] = [[b, pb], [b, pb]] has rank 1. The difference
d = ℓ₁ − ℓ₂ obeys d[n+1] = p·d[n] **for every input**, so A − BK always keeps
the eigenvalue p. The gains k = 1.601666 on both levels move only the common
mode, to 0.6. Levels start at (1, 0) m.

## Predict

- Motor: first command k₁ = 5.917 V at n = 5; θ settles to 1 rad with
  envelope 0.67ⁿ⁻⁵; at 6 s the error is below 1e−8 rad.
- Tanks: `difference` = 0.904837ⁿ m exactly; `common` = 0.5·0.6ⁿ m.

## Run, measure, change

Open [ct11_pole_placement.s7diagram](ct11_pole_placement.s7diagram), run
**6 s at 10 Hz** (60 samples). Open `motor_scope` (reference, angle, speed,
command) and `tank_scope` (both levels, difference, common, pump).

Edit: select `tank_k1`, **F4**, 1.601666 → 5, save a copy, reopen, rerun.
The levels and the pump change; `difference` does not change by a single
sample. Try a negative gain as well.

## Independent verification

The [reference](../../../s7tests/education_state_space_reference.hpp) derives K
by **Ackermann's formula** K = [0 1] W_c⁻¹ φ(A) from the closed-form ZOH model
and checks the scipy gains in the diagram within 1e−9, and the eigenvalues
of A − BK against e^(sh). The [test](../../../s7tests/education_state_space_smoke.cpp)
compares every recorded sample with the closed-loop recurrences (1e−12
relative), checks d[n] = pⁿ for several tank gains and det [B AB] = 0 for the
tanks.

## Failure experiment

Ask for both tank poles anyway: `scipy.signal.place_poles(diag(p, p), (b, b), [0.6, 0.7])`
(scipy 1.18.1) does **not** raise; it returns gains of order 10¹⁵ and
“computed poles” of order 10⁶. Always check the rank, and the computed
poles, before trusting a pole-placement result.

## Extension

Make the tanks unstable (τ < 0, p > 1): no feedback through this pump can
stabilize the difference (the system is not stabilizable). Then give the
pump unequal weights (b₁ ≠ b₂): what happens to the rank?

## Limitations

Ideal, unlimited voltage; no disturbances; exact model. CT14 asks what happens
when the model is wrong.

## Sources

[MIT 6.3100 Fall 2026, “Metric Based Design and State Space”](https://introcontrol.mit.edu/_static/fall26/lectures/Metric_Based_Design_and_State_Space.pdf)
(week 8 calendar; topic alignment). Åström and Murray, *Feedback Systems*, 2nd ed.,
[chapter 7, State Feedback](http://www.cds.caltech.edu/~murray/books/AM08/pdf/fbs-statefbk_24Jul2020.pdf):
reachability matrix (7.3), Theorem 7.1, Ackermann's formula (7.21).
[MIT 16.30 Fall 2010 lectures 10–12](https://ocw.mit.edu/courses/16-30-feedback-control-systems-fall-2010/pages/lecture-notes/)
(controllability, full-state feedback, pole placement; titles checked).
[scipy.signal.place_poles](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.place_poles.html).
Original S7 experiment. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [CT10](../CT10-state-space-modes/README.md). Next: [CT12](../CT12-lqr/README.md).
[Return to the learning route](../../index.md).
