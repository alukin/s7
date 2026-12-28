# S7 versus classical RK4 and independent implicit methods

**The universal claim that S7 is more accurate than classical RK4 is false.** One exact polynomial example reverses the ranking, and the nonlinear tests found reversals on the same equations with the same initial state and integration rate. The narrower result is that production S7 Gauss often delivered lower error at a given step rate. In the measured runs, RK4 generally reached a common accuracy target in less stepping time.

## Exact one-step comparison

Take \(u'=1\), \(u(0)=-1/2\), and \(y'=p(u)\), \(y(0)=0\). The exact solution at time 1 is the integral of \(p\) over \([-1/2,1/2]\). One classical RK4 step applies Simpson's weights at \(u=-1/2,0,1/2\). Two-stage Gauss evaluates the same polynomial at \(u=\pm\sqrt{3}/6\), with equal weights. Both comparisons use the same step and two-state equations.

| Polynomial | Analytic endpoint | Exact Gauss endpoint and absolute error | Exact RK4 endpoint and absolute error |
| --- | ---: | ---: | ---: |
| \(u^4\) | 1/80 | 1/144, error 1/180 | 1/48, error 1/120 |
| \(5u^4-14u^6\) | 1/32 | 23/864, error 1/216 | 1/32, error 0 |

The actual F64 S7 Gauss and independently evaluated Gauss endpoints agreed with those predictions to better than 10⁻¹⁴. F64 RK4 gave the exactly representable endpoint 1/32 on the second case. The ranking reversal exists in exact arithmetic. [Exact fractions and F64 endpoints](results/witnesses.json) · [Replay diagrams and traces](fixtures/)

## Accuracy on the nonlinear systems

Analytic truth comes from the Jacobi elliptic Duffing and pendulum solutions and the closed-form Stuart–Landau radius and phase. All tests used each integration step from 10 to 640 Hz. Both oscillators required position and crossing phase or radius and phase. The pendulum required angle and the correct signed sampled rotation counts. The comparison uses outward-rounded Arb error intervals for the declared observables. [Analytic solutions](../ANALYTIC_REFERENCES.md) · [Frozen plan](plan.json)

| Saturation or long-horizon example at equal step rate | Production S7 Gauss | Independent RK4 | Independent Gauss on the same equations |
| --- | ---: | ---: | ---: |
| Duffing amplitude 1, 80 Hz | 7.72×10⁻⁸ | 5.63×10⁻⁷ | 7.72×10⁻⁸ |
| Duffing amplitude 1, 640 Hz | 1.83×10⁻¹⁰ | 9.24×10⁻¹¹ | 1.84×10⁻¹¹ |
| Stuart–Landau a = 2, r₀ = 0.125, 320 Hz | 6.38×10⁻⁸ | 3.83×10⁻⁷ | 6.38×10⁻⁸ |
| Pendulum below the separatrix, lifted, 80 Hz | 6.31×10⁻⁸ rad | 1.77×10⁻³ rad | 1.88×10⁻⁸ rad |
| Same lifted pendulum, 320 Hz | 7.20×10⁻⁶ rad | 5.30×10⁻⁶ rad | 1.09×10⁻⁸ rad |

At equal rate and equal representation, production S7 Gauss won **36 of 42** comparisons against RK4 under the declared criteria. RK4 won **five** and one case was inconclusive. For Gauss versus independently solved Gauss on identical equations, the native control won **28**, S7 won **13**, and one was inconclusive. Numerically close values in the table have distinct full-precision bounds where a comparison declares a winner. [Certified runs](results/accuracy.json) · [Pairwise decisions](results/selections.json)

The two trapezoid implementations gave **40 bit-identical complete trajectories**. Eight of those matched pairs had the wrong sampled pendulum regime. In two other matched pairs, both implementations failed at 10 Hz, with the saved diagnostics preserved. In all, **234 of 238** nonlinear runs completed. This compares actual implementations of three integrators and also isolates what changes when the same discrete update is implemented outside S7.

The 640 Hz Duffing reversal is sensitive to the finite stage solve. In the isolated tolerance study on the same case, reducing both Gauss tolerances to 10⁻¹⁵ with the rounding term fixed lowered the S7 joint error from 1.83×10⁻¹⁰ to 4.34×10⁻¹¹. That comparison locates a recoverable part of the loss. On the lifted pendulum, the independent Gauss solver uses stage positions and its own stopping criterion. The earlier high-precision discrete replay further separates error of the underlying method from implementation effects. [Duffing tolerance sensitivity](../nonlinear_accuracy_followup/results/accuracy.json) · [Pendulum high-precision controls](../gauss_tolerance_followup/README.md#discrete-solve-versus-physical-accuracy)

The [investigation of the losses](LOSS_INVESTIGATION.md) reproduces all five same-equation accuracy reversals, separates the Gauss stage tolerance from the rounding allowance, and tests how saddle-gap drift produces the pendulum's angle error.

The [high-rate harmonic-oscillator follow-up](HIGH_RATE.md) takes S7 Gauss and RK4 to 65,536 Hz and encloses separately the truncation error and the departure of each F64 implementation from its exact-arithmetic update.

![Certified error at the same step rate for six nonlinear launches](figures/equal-step.png)

Crosses flag available errors from trajectories in the wrong sampled pendulum regime. Failed and inconclusive scores are omitted from the plotted curves and retained in the data. [Editable figure](figures/equal-step.svg)

## Stepping cost at a shared accuracy target

On the tested grids, RK4 had lower stepping time in **all 19** shared case/target comparisons on the same state representation, with disjoint observed timing ranges. For example, Duffing amplitude 1 at the 10⁻⁷ budget took **14.34 ms at 80 Hz** in S7 versus **1.52 ms at 160 Hz** in RK4. In the lifted pendulum, S7 could reach a smaller error than lifted RK4 anywhere on this grid. Direct RK4 nevertheless reached the 10⁻⁷ angle target on both launches at 640 Hz, highlighting the effect of representation on the comparison.

The table reports the fastest passing row on each tested grid. Times are medians and grids were fixed before the experiments.

| Launch and common error budget | Production S7 Gauss | RK4 on the same equations | RK4 on the direct pendulum equations |
| --- | ---: | ---: | ---: |
| Duffing amplitude 1, 10⁻⁷ | 80 Hz, 14.34 ms | 160 Hz, 1.52 ms | — |
| Stuart–Landau a = 2, r₀ = 0.125, 10⁻⁷ | 320 Hz, 20.62 ms | 640 Hz, 1.98 ms | — |
| Pendulum below, 10⁻⁵ rad | 20 Hz, 3.55 ms | 320 Hz, 1.37 ms | 320 Hz, 3.50 ms |
| Pendulum below, 10⁻⁷ rad | 80 Hz, 11.48 ms | No pass up to 640 Hz | 640 Hz, 6.99 ms |
| Pendulum above, 10⁻⁵ rad | 20 Hz, 3.54 ms | 320 Hz, 1.37 ms | 320 Hz, 3.66 ms |

![Work–precision comparison for six nonlinear launches](figures/work-precision.png)

Native Release stepping runs used GCC 16.2.1 with `-O3 -DNDEBUG`, one pinned core on a Ryzen 7 4700U, and seven measurements in forward and reverse configuration order. The timer covered the stepping loop. Compilation, probing and file I/O took place outside it. Timed repetitions were checked against the scored endpoint and solver work counters. The native controls carry F64 state directly, while the S7 times include graph runtime stepping. [Timing repetitions](results/timing.json) · [Common-target decisions](results/selections.json)

## Reproduce

From the repository root, use the existing headless Release build and the [research dependencies](../requirements.txt).

    bash s7_numeric_correctness/build-trace.sh s7l2 s7l2/build-numeric-research
    python3 s7_numeric_correctness/rk4_comparison/witnesses.py s7l2/build-numeric-research s7_numeric_correctness/out/rk4-comparison/witnesses
    python3 s7_numeric_correctness/rk4_comparison/compare_methods.py scan
    python3 s7_numeric_correctness/rk4_comparison/compare_methods.py measure
    python3 s7_numeric_correctness/rk4_comparison/compare_methods.py select
    python3 s7_numeric_correctness/rk4_comparison/plot.py

Use `--cpu` for a different available core. Pass `--data s7_numeric_correctness/out/rk4-comparison` to the plot script to plot a new run. The checked-in compact results regenerate the figures directly. [Build hashes](results/builds.json) · [Reference tests](results/reference-tests.log) · [Gauss and pendulum CTests](results/ctest.log)
