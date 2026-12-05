# FN08 — Which rule keeps the energy?

**40 minutes · Prerequisites: [FN05](../FN05-integration-rules/README.md), [FN06](../FN06-pole-maps/README.md).**

**Your question:** a frictionless mass on a spring keeps its energy forever.
Do three numerical integration rules keep it too?

## The model

x′ = v, v′ = −x (ω = 1 rad/s, mass and stiffness 1), with x(0) = 1 m and
v(0) = 0. The energy E = (x² + v²)/2 is 0.5 J at every time. The graph runs
three copies, each with its energy computed from its own x and v:

| Rule | Elements | One step from (x, v) |
| --- | --- | --- |
| Forward Euler | two `EulerIntegrator`s | x ← x + h v, v ← v − h x |
| Symplectic Euler | `SymplecticIntegrator` | v ← v − h x, then x ← x + h v (the new v) |
| Trapezoidal | two `TrapezoidIntegrator`s (implicit, coupled) | the bilinear rotation of [INTEGRATORS.md](../../../docs/INTEGRATORS.md#feedback-as-explicit-recurrences) |

## Predict, then run

- **Forward Euler:** multiplies x² + v² by exactly 1 + h² per step. At
  h = 0.1 s, the Scope's last sample is after 199 updates:
  E = 0.5·1.01¹⁹⁹ ≈ 3.62 J.
- **Symplectic Euler:** keeps x² + v² − h·x·v exactly, not the physical
  energy. Its energy oscillates in a narrow band around 0.5 J.
- **Trapezoidal rule:** keeps x² + v² exactly, so E = 0.5 J, but its phase lags.

Open [fn08_energy_drift.s7diagram](fn08_energy_drift.s7diagram), run **20 s at 10 Hz** and open
**Energy of each rule (J)**.

## Change the step

Set Run frequency **5 Hz** (h = 0.2 s), keep 20 s and predict the Euler
energy at the end: 0.5·1.04⁹⁹ ≈ 24 J (the Scope's last sample is after 99
updates). Does the symplectic band widen? Does the trapezoid change?

## Independent reference

- **Discrete check:** each rule's state is Mⁿ(1, 0) for its update matrix
  M ([INTEGRATORS.md](../../../docs/INTEGRATORS.md)), evaluated by Sylvester's
  formula.
  - Every x and v sample must agree within 1e−10, and 1e−9 for the implicit
    trapezoid stage.
  - The Euler energy must equal 0.5(1+h²)ⁿ.
  - The trapezoid energy must equal 0.5 J.
  - The symplectic samples must satisfy x² + v² − h·x·v = 1.
- **Symplectic band:** narrower than h·E at h = 0.1 s, and wider at h = 0.2 s.

These are properties of the linear oscillator. A nonlinear pendulum has no
such exact invariant for these rules ([OPEN_PROBLEMS.md](../../../docs/OPEN_PROBLEMS.md)).

```bash
cmake --build build --target s7tests_education_physics
ctest --test-dir build -R '^s7tests_education_physics$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## MIT material

[MIT 6.003 lecture 7: Discrete approximation of continuous-time systems](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec07/)
compares forward Euler, backward Euler and the trapezoidal rule on oscillators.
This original S7 experiment illustrates the topic; it does not reproduce an
MIT problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [FN07](../FN07-physical-analogy/README.md). Next: [FN09](../FN09-causal-memory/README.md).
[Return to the learning route](../../index.md).
