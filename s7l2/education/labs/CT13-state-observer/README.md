# CT13 — Estimating the speed nobody measures

**60 minutes · advanced · prerequisites: [CT11](../CT11-pole-placement/README.md).**
Original observer experiment aligned with MIT 6.3100, Fall 2026, weeks 11–12
(readings checked 2026-11-30). Linux, Studio or headless C++; no hardware or
noise plugin. Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Outcomes.** You will (1) design a Luenberger observer by pole placement on
the dual system, (2) predict the estimation error from e[n+1] = (A − LC)e[n],
(3) quantify the trade-off between fast convergence and sensor-noise
amplification, and (4) recognize an unobservable state.

## Plant, sensor and observers

CT11's motor (exact ZOH, h = 0.1 s) is driven open loop by u[n] =
sin(2π·0.2·nh) V and starts at x[0] = (0.5 rad, 0); the observers start at 0,
so the initial error is e[0] = (0.5, 0). Only the angle is measured, with an
explicit, **deterministic** sensor ripple d[n] = 0.02 sin(2π·2.5·nh) rad
(0.02·sin(πn/2): samples 0, 0.02, 0, −0.02):

```text
y[n] = θ[n] + d[n]
x̂[n+1] = A x̂[n] + B u[n] + L (y[n] − C x̂[n]),   C = (1, 0)
e[n+1] = (A − LC) e[n] − L d[n]                   (independent of u)
```

Each observer is one `StateSpace` element with A_o = A − LC, inputs
(voltage, measurement), B_o = [B L], C = I and D = 0 (causal memory). The
observability matrix [C; CA] = [[1, 0], [1, 0.0906346]] has rank 2. The gains
come from `scipy.signal.place_poles(Aᵀ, Cᵀ, poles)`, transposed.

| Observer | poles of A − LC | L | steady ripple amplitude, angle / speed error |
| --- | --- | --- | --- |
| `fast` | 0.2, 0.3 | (1.318731, 3.541193) | 0.02858 rad / 0.09407 rad/s |
| `slow` | 0.8, 0.85 | (0.168731, −0.006462) | 0.002599 rad / 0.000109 rad/s |

The amplitudes are |G(e^(jπ/2))|·0.02 with G(z) = −(zI − A + LC)⁻¹L; the
samples fall on that sinusoid at four phases.

## Predict

The fast observer's initial error is gone in about 1 s (0.3¹⁰ ≈ 6e−6), but it
passes the ripple to the speed estimate almost five times larger than the
ripple itself. The slow observer needs about 3 s (0.85³⁰ ≈ 0.008) and nearly
ignores the ripple.

The **speed-only** observer measures ω instead (C = (0, 1)): [C; CA] =
[[0, 1], [0, 0.818731]] has rank 1. With L = (0.0906346, 0.318731),
A − LC = diag(1, 0.5): its angle error stays at **0.5 rad forever**. No gain
can fix this: the angle does not affect the speed measurement.

## Run, measure, change

Open [ct13_state_observer.s7diagram](ct13_state_observer.s7diagram), run
**10 s at 10 Hz**. Compare `signal_scope` (true, measured and estimated
angle), `angle_error_scope` and `speed_error_scope`.

Edit: select `ripple`, **F4**, amplitude 0.02 → 0, save, reopen, rerun. Both
errors become pure decays: e[n] = (A − LC)ⁿ e[0].

## Independent verification

The [reference](../../../s7tests/education_state_space_reference.hpp) computes L
by Ackermann's formula on the dual (Feedback Systems 2e, Theorem 8.2 with the
duality (8.9)) and checks the scipy gains in the diagram within 1e−9. The
[test](../../../s7tests/education_state_space_smoke.cpp) compares every sample of
plant, sensor, observers and errors with the recurrences (1e−12 relative),
the clean-sensor errors with matrix powers, the late errors with the
steady-state formula above, and the speed-only angle error with 0.5 rad.

## Failure experiment

Move the fast poles further in (0.05, 0.1) with the generator and predict the
speed ripple before running. Then make an observer pole leave the unit circle:
the estimate diverges although the plant is fine.

## Extension

Replace the ripple with s7noise White Noise. The error variance then follows a
discrete Lyapunov equation; checking it needs several seeds and a confidence
interval, and choosing L optimally for given noise statistics is the Kalman
filter (IN07, and the `KalmanFilter` element).

## Limitations

Deterministic ripple instead of random noise; exact model and input. The
observer is in prediction form (it uses y[n] to estimate x[n+1]).

## Sources

MIT 6.3100 Fall 2026 calendar, [“State Estimation with Luenberger Observers”](https://introcontrol.mit.edu/_static/fall26/lectures/State_Estimation_with_Luenberger_Observers.pdf),
[“State Estimation Example”](https://introcontrol.mit.edu/_static/fall26/lectures/State_Estimation_Example.pdf)
and [“LQR Optimization of State Observers”](https://introcontrol.mit.edu/_static/fall26/lectures/LQR_Optimization_of_State_Observers.pdf)
(topic alignment). Åström and Murray, *Feedback Systems*, 2nd ed.,
[chapter 8, Output Feedback](http://www.cds.caltech.edu/~murray/books/AM08/pdf/fbs-outputfbk_24Jul2020.pdf):
observability matrix (8.4), Theorem 8.1, observer (8.8), duality (8.9) and
the noise trade-off at the end of section 8.2.
[MIT 16.30 Fall 2010 lecture 14](https://ocw.mit.edu/courses/16-30-feedback-control-systems-fall-2010/pages/lecture-notes/)
(open-loop and closed-loop estimators; title checked). Original S7
experiment. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [CT12](../CT12-lqr/README.md). Next: [CT14](../CT14-robustness/README.md).
[Return to the learning route](../../index.md).
