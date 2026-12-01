# CT14 — How wrong may the model be?

**60 minutes · advanced · prerequisites: [CT11](../CT11-pole-placement/README.md), [CT07](../CT07-stability-margins/README.md).**
Original robustness experiment aligned with MIT 6.3100, Fall 2026, week 13
(calendar checked 2026-11-30). Linux, Studio or headless C++; no hardware.
Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

**Outcomes.** You will (1) compute independent stability bounds for a gain
error, a plant-parameter error and a slower controller clock, (2) observe each
bound in the graph by stepping just inside and just outside it, and (3) tell
the physical plant, its discrete model and the sampled controller apart.

## Three layers, explicitly

1. **Physical plant:** CT11's motor (τ = 0.5 s, K = 2 rad/s per V), simulated
   at **100 Hz** with its exact ZOH matrices (`StateSpace`, `design_rate_hz`
   100). It stands in for the continuous motor: between controller updates the
   voltage is constant, so the 100 Hz model is exact at every 0.01 s.
2. **Sampled controller:** the CT11 gains K = (5.917100, 1.304931), computed
   every 0.01 s but **applied only when the clock rises**: a `PulseGenerator`
   (10 Hz, duty 0.5, phase 0.005 cycles) triggers a `SampleHold`
   (`rising_edge`). The held voltage is the controller's zero-order hold.
3. **Design model:** CT11's 10 Hz discrete motor. At t = 0.1 k the `nominal`
   loop equals CT11's loop exactly; the test checks this sample by sample.

The `test` loop is identical but adds `controller_scale` (controller gain error
g_c) before the hold and `motor_gain_ratio` (plant gain error g_p = K_true/K)
after it, and has its own clock `test_clock`.

## Predict: independent stability bounds

Before running, use the bounds below to predict, for each change in the next
section, whether the test loop settles or grows, and how fast. With held voltage, the loop at the clock instants is x[k+1] = (A_hc − g B_hc K) x[k],
g = g_c·g_p: **only the product matters**. Its characteristic polynomial
z² − t z + d has t and d linear in g, so Jury's conditions |d| < 1,
1 ∓ t + d > 0 give the gain bound in closed form. The interval bound is the
first h_c at which they fail.

| Plant | ρ at g = 1, 10 Hz | stable for 0 < g < | controller interval below |
| --- | --- | --- | --- |
| nominal τ = 0.5 s | 0.6703 | **3.8156** (11.63 dB) | **0.36384 s** |
| light load τ = 0.25 s | 0.6149 | 1.9125 | 0.19042 s |
| heavy load τ = 1.0 s | 0.8437 | 7.6408 | 0.67841 s |

At 100 Hz the clock period must be a whole number m of samples: m = 36
(2.7778 Hz) is stable with spectral radius 0.9612 per clock period; m = 37
(2.7027 Hz) grows with 1.0617. At 2.5 Hz (m = 40) it is 1.3574.

## Run, measure, change

Open [ct14_robustness.s7diagram](ct14_robustness.s7diagram), run **10 s at
100 Hz** (1000 samples). `angle_scope` shows reference, nominal and test
angle; `command_scope` the two held voltages (staircases of 0.1 s steps).

1. **Controller gain:** `controller_scale`, **F4**, 1 → 3.5 (spectral radius
   0.8102, slow ringing), then 4.0 (grows). Changing `motor_gain_ratio`
   instead gives the same curves.
2. **Sample interval:** `test_clock` frequency 10 → 5 Hz (stable), then 2.5 Hz
   (grows). Keep the run at 100 Hz: the controller clock, not the model rate,
   is the sample interval.
3. **Plant parameter:** paste the light-load matrices into `test_motor`:
   A = [[1, 0.009802640211919197], [0, 0.9607894391523232]],
   B = [[0.00039471957616160624], [0.07842112169535358]]. Now
   `controller_scale` 2 grows, although the nominal loop tolerates 3.8.

## Independent verification

The [reference](../../../s7tests/education_state_space_reference.hpp) computes the
ZOH matrices for any τ and h in closed form, the gain bound from Jury's
conditions and the interval bound by bisection, and checks the scipy values
(`brentq` on the spectral radius) in the [design fixture](../../../s7tests/fixtures/education_state_space_design.json)
within 1e−9. The [test](../../../s7tests/education_state_space_smoke.cpp)
compares every sample with a 100 Hz recurrence of clock, hold and plant, checks
the nominal loop against CT11 at every clock instant, and classifies measured
growth on each side of each bound (g = 0.9 and 1.1 times the bound; m = 36 and
37; the light plant at g = 2).

## Failure experiment

Set the Run frequency to 10 Hz. The `StateSpace` elements refuse: their
matrices were designed for 100 Hz and cannot be recalculated. A stability
bound is a statement about one model at one sample interval.

## Extension

Find the gain bound for the heavy load at a 5 Hz clock. Then add a one-sample
`Delay` (10 ms) between hold and motor: how much of the interval margin does a
computation delay consume?

## Limitations

The bounds are for this linear model with exact matrices; no saturation,
friction or noise. Clock frequencies that are not 100/m Hz give uneven hold
intervals, which the reference does not cover.

## Sources

MIT 6.3100 Fall 2026 [calendar](https://introcontrol.mit.edu/fall26/), week 13,
“Robustness to Modeling Error and Output Feedback Optimization” (no handout
was posted when checked; topic alignment only). Åström and Murray,
*Feedback Systems*, 2nd ed., [chapter 13, Robust Performance](http://www.cds.caltech.edu/~murray/books/AM08/pdf/fbs-robperf_24Jul2020.pdf).
[MIT 16.30 Fall 2010 lecture 20](https://ocw.mit.edu/courses/16-30-feedback-control-systems-fall-2010/pages/lecture-notes/)
(digital control basics; title checked).
[scipy.signal.cont2discrete](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.cont2discrete.html).
Original S7 experiment. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

Previous: [CT13](../CT13-state-observer/README.md).
[Return to the learning route](../../index.md).
