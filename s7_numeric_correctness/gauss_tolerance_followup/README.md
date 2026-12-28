# Gauss–Legendre stage tolerance near the pendulum separatrix

Tightening the F64 stage solve substantially reduced the long-horizon error on the tested lifted pendulum. Setting both absolute and relative tolerances to **10⁻¹⁵** and keeping the production **16ε** rounding term was the loosest tested setting that met the **1 µrad** angle target at every tested rate and on both sides of the separatrix. At 320 Hz it lowered the sampled error by **177–215×** for **16–17%** more measured stepping time.

![Certified angle error and stepping cost by stage tolerance](figures/tolerance-tradeoff.png)

The top panels show the certified maximum sampled angle error over 100 model time units. The bottom panels show median stepping time relative to production at the same rate and launch. Whiskers show the minimum and maximum of nine measurements. The shaded column is the separate lower-rounding-term diagnostic. [Editable SVG](figures/tolerance-tradeoff.svg) · [Accuracy matrix](results/accuracy.json) · [All timing repetitions](results/timing.json)

## What changed at each rate

| Step rate | Production maximum angle error, worse of the two launches | Loosest tested tolerance meeting 1 µrad on both launches | Maximum error with that tolerance | Added stepping time |
| ---: | ---: | ---: | ---: | ---: |
| 80 Hz | 6.31×10⁻⁸ rad | 10⁻¹³, production | 6.31×10⁻⁸ rad | Baseline |
| 160 Hz | 1.38×10⁻⁶ rad | 10⁻¹⁴ | 2.29×10⁻⁸ rad | 7–9% |
| 320 Hz | 7.25×10⁻⁶ rad | 10⁻¹⁵ | 4.08×10⁻⁸ rad | 16–17% |

All **30 pendulum runs completed**. Each below-threshold run had zero sampled odd-π band changes, and each above-threshold run had seven positive band changes, matching the analytic solution. The tolerance changes affected phase and sampled angle accuracy in this experiment. They did not move a measured trajectory across the separatrix.

At 320 Hz below the separatrix, production used 65,056 Newton iterations and finished the trajectory in a median 34.67 ms. The 10⁻¹⁵ setting used 73,768 iterations and took 40.34 ms. The comparison above the separatrix was 65,058 to 73,779 iterations and 34.57 to 40.41 ms. Every measured publication required at least one Newton iteration somewhere in its coupled stages, so the increase in work came from additional iterations rather than simply turning on Newton at previously uncorrected publications.

## Discrete solve versus physical accuracy

Production solves the Gauss stage equations in derivative units. It scales each residual by \((\mathrm{atol} + (\mathrm{rtol}+16\epsilon)M)/h\), where \(M\) is the largest magnitude among that component's base and two stage states. All but the last diagnostic kept the **16ε** term. Hence reducing the named tolerances by 100× can reduce the actual acceptance scale by less than 100×. The sampled normalized residuals are recorded with each variant's own denominator.

The independent 55-decimal trajectory uses Picard iteration to solve the stages in position variables, on the same represented steps and with the exact F64 values of the production tableau coefficients. Refining the 320 Hz controls to 75 decimals moved the largest sampled angle difference by at most 5.19×10⁻⁴² rad. On the below-separatrix 320 Hz control the exact mathematical tableau differed from the represented tableau by about 3.38×10⁻²¹ rad. Both comparisons are high-precision numerical checks. The reported physical errors use outward-rounded analytic Arb evaluations at every sample.

At 320 Hz the production angle trajectory differs from the independent discrete trajectory by up to \(7.20\times10^{-6}\) rad below the separatrix and \(7.25\times10^{-6}\) rad above it. With 10⁻¹⁵ tolerances these differences fall to \(4.07\times10^{-8}\) and \(3.37\times10^{-8}\) rad. The same graph, arithmetic, tableau, and line search were used across the variants. This isolates the effect of the stopping thresholds in this comparison. The residual error after tightening still includes the accumulated effects of a finite stage solve and F64 arithmetic. [Reference configuration and convergence checks](results/references.json) · [Per-case discrete and analytic errors](results/accuracy.json)

## Recommendation and failure boundary

**For a fixed 320 Hz rate and the tested 1 µrad requirement, use 10⁻¹⁵ as the candidate setting with the 16ε rounding term retained.** At 80 Hz production already met that requirement, and at 160 Hz the cheaper 10⁻¹⁴ setting met it. Tighter settings therefore have a clear use when the graph's rate and accuracy requirement warrant the extra Newton work. The results support qualifying a tighter accuracy setting across more model families before changing a global default.

The follow-up on Duffing and Stuart–Landau found that production had the best measured cost at equal accuracy after refining the rate grid. It also identified a fixed-rate Duffing case that benefited from tightening. [Operating ranges and accuracy–cost plots](../nonlinear_accuracy_followup/README.md)

The 1ε rounding-term diagnostic passed the pendulum matrix but failed the coupled-integration smoke case for a state near \(10^6\) and a time constant of \(10^{-4}\). A [saved scalar reproduction](fixtures/large-state.s7diagram) fails on the first attempted transition with the line-search diagnostic and a completed-step count of zero. Production, 10⁻¹⁵, and the 10⁻¹⁶ variant retaining 16ε all completed the same replay. This gives a concrete reason to retain the rounding allowance in further testing. The three targeted Gauss CTests passed at every setting that retained 16ε. [Fixture outcomes](results/large-state.json) · [Test results](results/ctest.log)

## Reproduce and inspect

The Release runtime variants were built on Linux from revision f07f67f40d871e45d2094f547fe9aff17c42cc44. The experiment recompiles just the runtime translation unit and relinks with the same other objects from the headless Ninja build. An untouched-library control matched the rebuilt production variant bit for bit and gave the same Newton counts on all six grids. Each measured row uses the same exact graph bytes within its rate and launch. Nine timed repetitions followed two warm-ups on one pinned CPU. Timing includes native stepping through the last publication, with graph compilation and observation outside the timed loop. [Frozen plan](plan.json) · [Build evidence](results/builds.json)

From the repository root, using the existing [research dependencies](../requirements.txt) and a headless Release Ninja build in **s7l2/build-numeric-research**:

    cmake --build s7l2/build-numeric-research --target s7core s7observe s7core_coupled_integration_smoke s7tests_gauss_predictions_smoke
    python3 s7_numeric_correctness/gauss_tolerance_followup/build_variants.py
    python3 s7_numeric_correctness/gauss_tolerance_followup/stage_reference.py
    python3 s7_numeric_correctness/gauss_tolerance_followup/study.py scan
    python3 s7_numeric_correctness/gauss_tolerance_followup/study.py measure
    python3 s7_numeric_correctness/gauss_tolerance_followup/plot.py

The compact inputs under [results](results/) regenerate the figure without rerunning the solver. Replays write full traces, compressed high-precision stage reference trajectories, and rebuilt shared libraries to the ignored directory `s7_numeric_correctness/out/gauss-tolerance-followup/`. The production tolerances in the checkout were used as the baseline. All tolerance treatments live in the isolated experimental libraries.
