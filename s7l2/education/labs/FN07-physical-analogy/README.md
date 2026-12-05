# FN07 — A circuit and a spring obey one equation

**35 minutes · Prerequisites: [CT02](../CT02-damped-modes/README.md), [FN05](../FN05-integration-rules/README.md).**

**Your question:** why do a series RLC circuit and a mass on a damped spring
draw the same curve, and what exactly corresponds to what?

## The two models

| Circuit (series R, L, C driven by V) | Spring (mass m, damper b, spring k, force F) |
| --- | --- |
| L q″ + R q′ + q/C = V | m x″ + b x′ + k x = F |
| charge q (C), current i = q′ (A) | displacement x (m), velocity v = x′ (m/s) |
| L = 1 H, R = 0.5 Ω, C = 0.25 F, V = 1 V | m = 1 kg, b = 0.5 N·s/m, k = 4 N/m, F = 1 N |

Divide each by its first coefficient: both become
`s″ + 0.5 s′ + 4 s = 1` in their own units. The correspondence is
L ↔ m, R ↔ b, 1/C ↔ k, V ↔ F, q ↔ x and i ↔ v. With ω₀ = √(k/m) = 2 rad/s
and ζ = b/(2√(km)) = 0.125, both start at rest and settle at
F/k = C·V = 0.25 (m or C).

## Predict, then run

The graph builds each model from a weighted sum and two
`EulerIntegrator`s, as in CT02. `circuit_rate_of_change` computes
di/dt = 1·V − 0.5·i − 4·q; `spring_rate_of_change` computes
dv/dt = 1·F − 0.5·v − 4·x.

Open [fn07_physical_analogy.s7diagram](fn07_physical_analogy.s7diagram). Predict:
- the first overshoot of q and x, and their final value;
- whether the two Scopes will differ.

Run **10 s at 100 Hz** (h = 0.01 s). The two Scopes show the same numbers in
different units: the solver cannot tell a circuit from a spring. As in
FN05, Scope shows each integrator's stored state x[n] at time (n+1)h.

## Break the analogy, then restore it

Select `circuit_rate_of_change`, press **F4** and change its weights to
`[1, −2, −4]`, which means R = 2 Ω. Rerun: the circuit now settles without
overshoot (ζ = 0.5), and the spring does not change. To make the spring match
again, which one spring weight must change, and to what? (b = 2 N·s/m:
R ↔ b.) Then make the mass m = 2 kg: why must all three spring weights
change, not just one?

## Independent reference

- **Discrete check:** each forward-Euler state is z[n] = z* + Mⁿ(z₀ − z*),
  with M = [[1, h], [−k h, 1 − b h]] and z* = (F/k, 0). Mⁿ is evaluated by
  Sylvester's formula from M's eigenvalues, not by stepping the loop. Every
  saved sample of all four channels must agree within
  `1e−10 × max(1, |reference|)`, and the circuit and spring values must be
  identical.
- **Physical check:** the continuous underdamped step response is
  `x(t) = (F/k)(1 − e^(−ζω₀t)(cos ω_d t + (ζω₀/ω_d) sin ω_d t))`, with
  ω_d = ω₀√(1−ζ²). At h = 0.01 s the largest error is below 0.02 m, and
  halving h halves it (ratio 1.8–2.2): forward Euler is first order.
- **R = 2 Ω edit:** the circuit follows the reference with b = 2 while the
  spring keeps b = 0.5.

```bash
cmake --build build --target s7tests_education_physics
ctest --test-dir build -R '^s7tests_education_physics$' --output-on-failure -V
```

The [test](../../../s7tests/education_physics_smoke.cpp) loads the
[saved graph](fn07_physical_analogy.s7diagram) with the production loader; the
[reference formulas](../../../s7tests/education_physics_reference.hpp) are test-only.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## MIT material

[MIT 6.003 lecture 4: Continuous-time systems](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec04/)
covers the differential-equation models of circuits and mechanical systems.
This original S7 experiment illustrates the topic; it does not reproduce an
MIT problem or imply MIT endorsement. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [FN06](../FN06-pole-maps/README.md). Next: [FN08](../FN08-energy-drift/README.md).
[Return to the learning route](../../index.md).
