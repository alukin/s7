# Gauss–Legendre tolerances and step rate in Duffing and Stuart–Landau

After refining the rate grid, production F64 stage tolerances either gave the lowest median stepping time or had overlapping timing ranges at every accuracy target reached by a tighter setting. Tightening still helped when the step rate was fixed. For Duffing at initial amplitude 0.25 and 144 Hz, setting the absolute and relative stage tolerances to 10⁻¹⁴ met a 10⁻⁹ error budget. Production first met that budget at 184 Hz on the refined grid. The 144 Hz run took about 15% longer. The [lifted pendulum result](../gauss_tolerance_followup/README.md) is another fixed-rate case where tightening materially improved accuracy.

## The rate grid changed the cost conclusion

The coarse 10–640 Hz screen suggested that tightening could save about 28% at the 10⁻⁹ target for Duffing at amplitude 0.25. The fastest passing production run was 320 Hz at 33.68 ms. The fastest tighter run was 160 Hz at 24.13 ms. We then tested ten rates from 128 to 208 Hz for all four tolerances. All three tighter settings first passed at 144 Hz, while production first passed at 184 Hz. The tighter run spent more time because it took more Newton iterations over the same trajectory. These are first passing **tested** rates. [Coarse selections](results/selection.json) · [Refined selection](results/confirmation-selection.json)

| Setting at the 10⁻⁹ target | Step rate | Position error divided by amplitude | Phase error (rad) | Total Newton iterations | Median stepping time and observed range |
| --- | ---: | ---: | ---: | ---: | ---: |
| Production, 10⁻¹³ | 184 Hz | 9.36×10⁻¹⁰ | 9.43×10⁻¹⁰ | 36,801 | 19.41 ms (19.32–19.55) |
| Tightened, 10⁻¹⁴ | 144 Hz | 8.31×10⁻¹⁰ | 8.38×10⁻¹⁰ | 46,798 | 22.27 ms (22.17–22.97) |

The separate nine-repeat paired run confirmed the ordering. The 184 Hz production median was 19.01 ms (18.84–19.06) and the 144 Hz tightened median was 21.91 ms (21.78–22.39). The maximum phase error from applying the same crossing reconstruction to exact analytic samples was 8.86×10⁻¹⁶ rad at 184 Hz and 3.02×10⁻¹⁵ rad at 144 Hz. [Paired repeats](results/confirmation-paired-retiming.json) · [Refined error bounds](results/confirmation-accuracy.json) · [Refined timing repetitions](results/confirmation-timing.json)

![Error versus rate for Duffing position and phase and Stuart–Landau radius and phase](figures/rate-and-error.png)

The upper-left plot shows the larger of the two scored Duffing errors and labels the fastest passing rate in each group. In the other panels the production and 10⁻¹⁵ curves almost coincide. [Editable SVG](figures/rate-and-error.svg)

## Tested operating ranges

The table gives the coarsest passing production step rate in Hz for each model and error budget. A pass requires both certified upper bounds to fall within the budget. The dash indicates that every tested production rate exceeded the budget. The only extra passing case and rate on the coarse grid from tightening was the amplitude-0.25 Duffing launch at 160 Hz for the 10⁻⁹ target. All settings yielded the same trajectory at the sole 10⁻¹¹ pass, Duffing amplitude 0.25 at 640 Hz. Every tested configuration exceeded the 10⁻¹³ budget.

| Model and launch | 10⁻³ | 10⁻⁵ | 10⁻⁷ | 10⁻⁹ | 10⁻¹¹ |
| --- | ---: | ---: | ---: | ---: | ---: |
| Duffing, amplitude 0.25 | 10 | 20 | 80 | 320 coarse, 184 refined | 640 |
| Duffing, amplitude 1 | 10 | 40 | 80 | 320 | — |
| Duffing, amplitude 4 | 40 | 160 | 640 | — | — |
| Stuart–Landau, a = 0.25 and r₀ = 0.125 | 40 | 160 | 320 | — | — |
| Stuart–Landau, a = 2 and r₀ = 0.125, 1, or 2 | 40 | 160 | 320 | — | — |
| Stuart–Landau, a = 8 and r₀ = 0.125 | 40 | 160 | 320 | — | — |
| Stuart–Landau, a = 8 and r₀ = 2 | 40 | 160 | 640 | — | — |

Of the 63 model-and-rate combinations per setting on the coarse grid, 49 passed at 10⁻³, 32 at 10⁻⁵ and 20 at 10⁻⁷ for each setting. At 10⁻⁹, production passed four and each tighter setting passed five. In 22 of 63 combinations, all four settings gave bit-identical sampled trajectories.

![Stepping time at common certified error targets for nine oscillator launches](figures/accuracy-frontiers.png)

Each point is the lowest median stepping time among the passing rates for that group on the coarse grid. The dotted line marks the target used in the focused rate scan. Blank regions indicate budgets that every run in the panel exceeded. [Editable SVG](figures/accuracy-frontiers.svg) · [Coarse error bounds](results/accuracy.json) · [Coarse timing repetitions](results/timing.json)

## Transient radius and late phase

For Stuart–Landau, which observable controls the step rate depends on the launch. At 320 Hz with a = 8 and r₀ = 2, the largest radius error occurred during radial relaxation and was about 350 times the late radius error. At the same rate with a = 2 and r₀ = 0.125, the maximum phase error in the late window was about 15 times the transient maximum.

| Production at 320 Hz | Window change | Transient radius error | Late radius error | Transient phase error (rad) | Late phase error (rad) |
| --- | ---: | ---: | ---: | ---: | ---: |
| a = 2, r₀ = 0.125 | t = 4 | 5.16×10⁻¹⁰ | 5.16×10⁻¹⁰ | 4.17×10⁻⁹ | 6.38×10⁻⁸ |
| a = 8, r₀ = 2 | t = 1 | 1.82×10⁻⁷ | 5.16×10⁻¹⁰ | 5.26×10⁻⁸ | 5.15×10⁻⁸ |

## Measurement and scope

All 292 oscillator runs completed and yielded conclusive scores. Three untouched-library control runs matched the rebuilt production library bit for bit. Four isolated F64 Release libraries used equal absolute and relative tolerances of 10⁻¹³, 10⁻¹⁴, 10⁻¹⁵ and 10⁻¹⁶, each with the production 16ε rounding term. The graph was identical across tolerances for each launch and rate. All four variants also completed the saved large-state stiff-equilibrium fixture and agreed within one F64 ULP with the expected Gauss Padé endpoint. The three targeted Gauss CTests passed under each library and the four observer tests passed. [Build evidence](../gauss_tolerance_followup/results/builds.json) · [Equilibrium outcomes](results/equilibrium.json) · [CTest log](results/ctest.log) · [Observer test log](results/scoring-tests.log)

The state was observed at every integration step. The analytic references use the grid t = n/fₛ over 200 model time units for Duffing and 50 for Stuart–Landau. Duffing position error uses the sampled maximum divided by initial amplitude. Duffing phase uses the timing of downward zero crossings reconstructed from sampled position and velocity by cubic Hermite interpolation. Each crossing bracket required a strictly negative derivative bound and the full run had to match the exact crossing count. Stuart–Landau radius uses the absolute error at unit-cycle scale. Phase uses the accumulated principal angle of successive planar samples, with each increment bounded away from ±π. The transient covers t < 8/a and the late window begins at t = 8/a. Arb at 160-bit precision encloses the declared sampled and reconstructed observables. The bounds apply to those observables over the stated horizons. [Analytic references](../ANALYTIC_REFERENCES.md) · [Coarse plan](plan.json) · [Refined plan](confirmation-plan.json)

Stepping timings came from one pinned core on an AMD Ryzen 7 4700U. Each matrix entry uses seven repeats in forward and reverse configuration order. The timed section covers native runtime stepping only. Each timed repeat matched the scored endpoint and Newton count. Overlap refers to observed minima and maxima. Rates, tolerances and target comparisons apply to the tested grids and host.

## Reproduce

Use the headless Release build and runtime variants from the [pendulum follow-up](../gauss_tolerance_followup/README.md#reproduce-and-inspect) and the [Python dependencies](../requirements.txt). From the repository root, run the following sequence. Use the same available logical CPU for both `measure` invocations if you override the saved CPU 2 with `--cpu`.

    study=s7_numeric_correctness/nonlinear_accuracy_followup/study.py
    python3 "$study" scan
    python3 "$study" measure
    python3 "$study" select
    python3 "$study" equilibrium
    refined=s7_numeric_correctness/nonlinear_accuracy_followup/confirmation-plan.json
    refined_out=s7_numeric_correctness/out/nonlinear-accuracy-followup/confirmation
    python3 "$study" scan --plan "$refined" --out "$refined_out"
    python3 "$study" measure --plan "$refined" --out "$refined_out"
    python3 "$study" select --plan "$refined" --out "$refined_out"
    python3 s7_numeric_correctness/nonlinear_accuracy_followup/test_observables.py
    python3 s7_numeric_correctness/nonlinear_accuracy_followup/plot.py

The plotting script reads the [saved compact results](results/) by default. Use `--data` to point it at a directory containing a new coarse and refined run, with refined filenames prefixed by `confirmation-`. Replays write full hexadecimal traces and exact graph inputs to the ignored directory `s7_numeric_correctness/out/nonlinear-accuracy-followup/`.

The [observation-rate follow-up](../observation_rate_followup/README.md) holds selected trajectories fixed and measures how reading them less often affects reported peaks, phase and event detection.
