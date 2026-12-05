# FN10 — Same circuit, two discrete models

**40 minutes · Prerequisites: [FN05](../FN05-integration-rules/README.md), [CT01](../CT01-first-order/README.md), [CT03](../CT03-sample-time/README.md).**

**Your question:** a computer cannot run the RC circuit itself, only a
discrete model of it. How do two models differ from the circuit, and from
each other, as the sample period changes?

## The circuit and its models

RC low-pass: τ v′ = u − v with τ = RC = 0.1 s, v(0) = 0. The input is
u = sin(2π·2 t) V. At 2 Hz the circuit's gain is 1/√(1+(ωτ)²) = 0.623 and
its phase is −atan(ωτ) = −51.5°.

| Model | Update | Pole |
| --- | --- | --- |
| Zero-order hold (ZOH): exact if the input were held constant between samples | v[n+1] = p v[n] + (1 − p) u[n] | p = e^(−h/τ), the circuit's own pole |
| Forward Euler | v[n+1] = v[n] + (h/τ)(u[n] − v[n]) | 1 − h/τ |

The graph draws the ZOH model as `zoh_in`, `zoh_sum`, `zoh_memory` and `zoh_pole`. The
Euler model is `euler_error` (weights ±1/τ) and an `EulerIntegrator`.

## Predict, then run

At h = 0.01 s (100 Hz), the ZOH pole is e^(−0.1) = 0.9048 and the Euler pole
0.9. Open [fn10_continuous_discrete.s7diagram](fn10_continuous_discrete.s7diagram), run **3 s at 100 Hz**
and compare `input`, `zoh` and `euler` in the Scope. After about 0.5 s the
start-up transient (τ = 0.1 s) has died out: read each model's gain as its
steady peak over the input's 1 V peak, and its phase from the time between
the input's peak and the model's peak (phase = −360° × 2 Hz × lag). Compare
them with the circuit's 0.623 and −51.5° (a lag of about 72 ms).

## Slow the sampling down

For h = 0.05 s (20 Hz), set the Run frequency **and** the two ZOH gains. Like
FN05, the numbers are fixed in the graph:

| Setting | 100 Hz | 20 Hz |
| --- | --- | --- |
| zoh_pole.factor | 0.9048374180359595 | 0.6065306597126334 |
| zoh_in.factor | 0.09516258196404048 | 0.3934693402873666 |

The Euler weights stay ±10 (they are 1/τ). The Euler pole is now 0.5, far
from the circuit's 0.607. Which model is closer to the circuit?

Measure it: at every rate here, forward Euler's largest error is the
smaller one (0.18 V against 0.21 V at 20 Hz, 0.032 V against 0.041 V at
100 Hz). The ZOH model has the circuit's exact pole, but it assumes the
input is held constant between samples. A sine is not, so the model lags by
about half a sample, and that costs more than Euler's pole error. "Exact
pole" is not "exact response".

## Independent reference

- **Discrete check:** for u[k] = sin(θk) with θ = ωh, a first-order update
  s[n+1] = p s[n] + g u[n] from s[0] = 0 has the closed form
  s[n] = g·Im((e^(jθn) − pⁿ)/(e^(jθ) − p)), a geometric sum. Each model's
  every sample must agree within 1e−10, and the source must equal sin(θn).
- **Physical check:** the circuit's response is
  v(t) = (sin ωt − ωτ cos ωt + ωτ e^(−t/τ))/(1 + (ωτ)²). Both models'
  errors shrink when h halves (ratio above 1.7), grow at h = 0.05 s, and
  at each of the three rates the Euler error is the smaller one.

```bash
cmake --build build --target s7tests_education_physics
ctest --test-dir build -R '^s7tests_education_physics$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## MIT material

[MIT 6.003 lecture 7: Discrete approximation of continuous-time systems](https://ocw.mit.edu/courses/6-003-signals-and-systems-fall-2011/resources/mit6_003f11_lec07/).
This original S7 experiment illustrates the topic; it does not reproduce an
MIT problem. Diagrams/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [FN09](../FN09-causal-memory/README.md).
[Return to the learning route](../../index.md).
