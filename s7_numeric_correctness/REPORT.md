# S7 nonlinear systems comparison

## Conclusion

**S7 can run accurate numerical models. The accuracy depends on the integrator, state representation, stage solve, and arithmetic.** At equal step rate on equal equations, production S7 Gauss won 36 of 42 accuracy comparisons against classical RK4. RK4 won five and one was inconclusive. Exact one-step examples establish that either method can win. A separate check found 40 bit-identical complete runs between S7 and independent trapezoid, including eight matched pairs with the wrong sampled pendulum regime. The independent controls reproduce the principal accuracy effects observed in the causal runtime. [Method comparison](rk4_comparison/README.md)

The five observed S7 Gauss losses to RK4 came from the finite stage solve. Tightening only the stopping tolerance reversed all five on the same equations. In the lifted pendulum, substituting the measured early saddle-gap drift into the analytic solution reproduced the production angle trajectory to within 5% of its original maximum error. A smaller rounding allowance also beat direct RK4 on the 640 Hz pendulum cases, with a line-search failure in the large-state stiff-equilibrium fixture. [Cause and replay evidence](rk4_comparison/LOSS_INVESTIGATION.md)

Higher step rates eventually worsened F64 accuracy in the tested harmonic oscillator. S7 Gauss and native RK4 reached their lowest observed F64 errors at 2,048 Hz. At 65,536 Hz those errors were 7.6× and 5.9× larger, respectively, while the exact-arithmetic updates kept converging. Matched native F128 controls continued fourth-order convergence through 262,144 Hz. The production S7 Gauss solver is F64-only. [Rate sweep](rk4_comparison/HIGH_RATE.md) · [Arithmetic-width experiment](rk4_comparison/ARITHMETIC_WIDTH.md)

**The first improvement is to make Gauss stage acceptance more reliable on sensitive trajectories while preserving convergence on stiff, large-state problems.** The trapezoid rounding-cycle regression belongs alongside that work. The implementation priorities and their acceptance checks are in [S7 improvement recommendations](RECOMMENDATIONS.md).

![Stage tolerance and rounding allowance explain the tested Gauss accuracy losses](rk4_comparison/figures/gauss-loss-investigation.png)

## Original sweep

**Baseline** f07f67f40d871e45d2094f547fe9aff17c42cc44, clean at the start. The primary headless Release build used GCC 16.2.1, F64, and an AMD Ryzen 7 4700U. The [measurement plan](frozen-plan.json) fixed the grid, prediction targets and sample boundary before scoring. [Analytic derivations and reference implementations](ANALYTIC_REFERENCES.md) · [Environment](results/environment.json)

**Result.** Across 699 S7 runs, 596 completed, 61 encountered a runtime failure, and 42 were rejected by validation. The independent scalar matrix contains 912 runs, including classical RK4 and Gauss on the direct pendulum. It contains 850 complete traces and 62 failures. On 450 same-method complete pairs, the recorded values agreed bit for bit. Those matches include cases where both trajectories give the wrong physical regime.

| S7 case | Complete | Runtime failure | Validation rejection |
| --- | ---: | ---: | ---: |
| Pendulum | 208 | 26 | 42 |
| Stuart–Landau | 158 | 4 | 0 |
| Duffing | 58 | 14 | 0 |
| Logistic | 172 | 17 | 0 |

## C00 · Measurement and publication

Both A/B declaration orders passed the repository's local conformance tests. The unmodified saved Gauss oscillator stayed within 1.29×10⁻¹⁴ in maximum component error over the scored publications. Recompiling the logistic graph from the same input yielded identical publications. An injected wrong feedback sign, a shifted trace, and an incomplete trace each triggered its intended diagnostic.

The first certificate covers all 65 logistic publications at 32 Hz over physical time [0,2]. Euler's maximum error was 0.00323508365493, exceeding the frozen tolerance of 0.003. This is an accuracy-target failure of the measured Euler run. The harness acceptance and negative controls passed. [C00 summary](results/c00-summary.json) · [Certificate](results/c00-logistic-certificate.json)

## C01 · Pendulum near the separatrix

The [sampling-frequency follow-up](separatrix_followup/README.md) encloses the real trapezoid trajectory, locates the sampled regime changes across rates, and compares S7 methods at the same certified accuracy target. It includes editable SVG and PNG figures.

The central cases use δ=±10⁻⁵ for 100 model time units. The matrix also includes the declared confirmation cases at ±10⁻³ and ±10⁻⁷ and an ordinary libration from q=1.5. The one-way Gauss angle stage receives the lifted \(v,s,c\) block's trial states. The raw compile records expose the block and input membership. Direct Gauss validation rejects the Trig operation in its varying derivative cone.

| At 20 Hz, δ=−10⁻⁵ | Maximum angle error (rad) | Positive odd-π band changes | Evidence |
| --- | ---: | ---: | --- |
| S7 direct Euler | 188.71516 | 31 | Certified sampled result |
| S7 direct Euler–Cromer | 56.56403 | 9 | Certified sampled result |
| S7 direct trapezoid | 56.56461 | 9 | Certified and bit-identical to scalar recurrence |
| S7 lifted trapezoid | 6.22748 | 0 | Certified sampled result |
| S7 lifted Gauss | 4.3346243×10⁻⁶ | 0 | Certified sampled result |
| Scalar direct RK4 | 0.13188 | 0 | Certified sampled result |
| Scalar direct Gauss | 0.00698225 | 0 | Certified sampled result |

The exact below-threshold trajectory has zero sampled odd-π band changes. The exact above-threshold trajectory has seven positive band changes and a different period definition. At 5 Hz, lifted Gauss already meets the 0.1-rad budget and the correct sampled regime for both central launches, with angle maxima 0.00109588 and 0.000758483 rad. Every tested lifted-Gauss rate meets these two criteria for the central launches. Four additional parameter combinations absent from the initial plan and pilot also met their frozen sampled targets. Both confirmations near the separatrix matched the analytic sampled crossing counts. [Confirmation plan](confirmation-plan.json) · [Confirmation results](results/confirmation.json) No direct S7 method that executes meets the central angle budget at the tested rates. Above the threshold, lifted trapezoid has zero sampled crossings at every measured rate for the central launch and loses the rotational regime. Below the threshold, direct trapezoid has the wrong regime on every complete central run. The scalar direct Gauss control shows how much accuracy changes when the same tableau is applied to the two original equations.

Refinement is nonmonotone beyond the useful range of the production F64 solve for the most sensitive launches. At δ=−10⁻⁵ and 160 Hz the observed error is 1.37×10⁻⁶ rad. An independent 55-digit evaluation of the same lifted Gauss discrete method, using the same represented step, gives 1.06×10⁻⁹ rad. The later stage-acceptance experiment isolates the cause of the accuracy losses at 320 and 640 Hz. [Pendulum certificates](results/certificates/) · [Angle and invariants figures](figures/README.md) · [Stage-acceptance experiment](rk4_comparison/LOSS_INVESTIGATION.md)

## C02 · A real contractive step rejected in F64

The [rounding-cycle follow-up](trapezoid_followup/README.md) adds a regression, tests a narrow midpoint recovery, and replays the full pendulum matrix against this baseline.

The 10 Hz direct trapezoid launch at δ=−10⁻⁵ reproduces the pilot count of 859 publications, followed by a fault on call 860. Simply reversing declaration order leaves the fault boundary unchanged. The independent replay matches every successful graph sample and isolates the first rejected transition at the pending base \(q=\mathtt{0x1.dc92ab9e05380p+5}\), \(v=\mathtt{0x1.26c9cae8f5341p-3}\). The last valid **publication** is the preceding state at physical time 85.8. The rejected transition starts at the following state, physical time 85.9. Retry preserves the previous publication and the completed step count.

The real fixed-point map has infinity-norm Lipschitz constant at most 0.05 because \(|\cos q|\le1\). However, the rounded map alternates between adjacent angle candidates and velocity candidates 13 ulps apart. The normalized velocity correction is 2.5067635×10⁻¹⁵, above the component's approximately 2.5568805×10⁻¹⁶ absolute tolerance after scaling. The high-precision Picard and root solves agree to about 4.1×10⁻⁸⁷. Their endpoint rounds to a velocity between the cycle candidates. Regrouping the operations changes the resulting binary64 iterate. It was tested only in the independent replay.

The runtime error suggests reducing the step because real contraction is required. This failure is a rounding cycle in a contractive map. The [regression](../s7l2/s7core/tests/trapezoid_smoke.cpp) checks the rejection boundary, published ports after retry, a passing one-ulp neighbor, and rejection of a wide two-cycle. The experimental midpoint recovery is documented separately. [Single-transition fixture](fixtures/trapezoid_fault.s7diagram) · [Exact diagnosis](results/c02-central.json) · [36-run sensitivity matrix](results/c02-summary.json)

## C03 · Stuart–Landau oscillator

All 162 S7 configurations cover inward, outward and on-cycle starts. At \(a=b=2,\ r_0=1/8\), 160 Hz Euler has maximum radial error 0.05487 and maximum unwrapped phase error 0.07901 rad over 50 time units. Gauss at the same grid gives about 8.26×10⁻⁹ in radius and 1.02×10⁻⁶ rad in phase. The accepted S7 and scalar Euler traces agree exactly here. The radial and phase errors use the analytic signal sampled on the same grid. The energy-balance calculation integrates the analytic input and separately estimates the observation quadrature error. For this case at 160 Hz, that input quadrature error alone reaches 6.11×10⁻⁶. The phase, event and balance summaries are empirical reductions. The companion certificates enclose the sampled Cartesian errors. [Stuart–Landau figure](figures/05-stuart-landau.svg)

## C04 · Hardening Duffing oscillator

At amplitude 1 and 80 Hz across 200 model time units, the sampled trapezoid position error is about 0.00510 and the sampled energy error is about 3.26×10⁻⁵. The largest paired downward crossing drift is 0.00411 time units. Gauss's certified sampled position error is about 7.26×10⁻⁸, with an empirical paired crossing drift of 5.86×10⁻⁸. Over the 200-unit horizon Gauss meets the 0.001 position target at 10 Hz for amplitude 1. Trapezoid first meets it at 320 Hz in the deployed matrix. The short-horizon rows retain 20-unit comparisons from the same initializations. All methods operate on the same two-state representation, so the higher-order Gauss result here has no pendulum lift to credit. [Duffing comparison](figures/06-duffing-logistic.svg)

## C05 · Logistic growth

At \(r=4,x_0=1/8\), Euler first exceeds one at sample 3 at 2 Hz. The sample at 4 Hz with \(rh=1\) approaches its limiting value monotonically across the tested horizon. At \(r=16,x_0=2\), the 2 Hz trapezoid case fails its first transition and the endpoint quadratic has negative discriminant. The matrix retains loss of positivity, first reversed step, envelope crossing and execution failure separately. All tested methods preserve the exactly represented equilibrium in the completed configurations. [Logistic map and certificate](figures/06-duffing-logistic.svg) · [Euler crossing case certificate](results/certificates/s7-logistic-r4-x0.125-direct-euler-2hz.json)

## C06 · Cost, Studio and attribution

Timings use native C++ Release builds on the same host, one warm-up and seven timed repetitions per recorded configuration. Compile, stepping and observer-plus-hex-encoding time are separate. Terminal checksums consume the measured trajectories. Stepping totals exclude trace writes, although the per-step clock reads and interleaved capture can influence very short cases. The JSON gives min, median and max. Native Gauss and S7 use different nonlinear stage implementations, so their derivative-vector counts measure solver work rather than a pure graph overhead. S7 does not expose corresponding trapezoid or ordinary Euler counts. These timings are empirical.

At 20 Hz on the lifted pendulum, S7 and the scalar Gauss control both meet the 0.1-rad target. At comparable measured accuracy, the native trajectory and the S7 trajectory differ by about 4.8×10⁻⁸ rad. Native direct Gauss meets the target without the lift on this grid, but its sampled angle error is approximately 0.00698 rad. The equal-step results therefore separate a method comparison from a representation comparison. At 20 Hz the direct scalar Gauss control used 77,916 derivative vectors and the lifted S7 Gauss used 79,930. Median stepping times were 4.46 ms and 6.73 ms. The comparable work counts cover derivatives of different dimensions and exclude Jacobian factorization and graph dispatch. At the common Duffing amplitude-1 position target of 0.001 over 200 units, the coarsest passing S7 Gauss and trapezoid grids were 10 and 320 Hz. Their median measured stepping times were 4.54 and 90.7 ms. At the Stuart–Landau two-metric target, Gauss first passed at 10 Hz and trapezoid at 160 Hz, with median stepping totals 1.93 and 14.1 ms. [Measured S7 and matched timing rows](results/timing.json) · [Independent RK4 and direct Gauss timings](results/timing-external.json)

The six editable Studio diagrams passed the static structure and geometry checks and completed their saved durations headlessly. Each also loaded, ran, reran and displayed a populated Scope in the Linux Release Studio build from December 22. The headless measurements use the stated baseline. Studio captures from the GUI checks are local artifacts. [Diagram index](diagrams/README.md) · [Figures](figures/README.md) · [Headless run results](results/demonstrations.json)

| Comparison | Outcome under the measured conditions |
| --- | --- |
| Direct trapezoid versus scalar matched update, central pendulum at 20 Hz | Exact sampled tie on each side. Both sample the wrong below-threshold regime. |
| Lifted Gauss versus deployed direct methods, central pendulum at 5–160 Hz | Lifted Gauss wins the declared sampled angle target on both launches. The comparison changes both method and representation. |
| Lifted Gauss versus scalar lifted Gauss, 20 Hz central launches | Both pass the angle budget. Certified sampled rankings depend on the branch and solve details. |
| S7 versus direct scalar Gauss at a comparable count of derivative vectors, central below-threshold pendulum at 20 Hz | S7 loses stepping time (6.73 vs 4.46 ms). The lifted S7 trajectory has lower sampled angle error. |
| Graph runtime versus a general independent numerical advantage | Inconclusive. Matched scalar results reproduce the main effects and the host study does not establish an independent accuracy advantage from causal execution. |

## Result files

- [S7 versus classical RK4](rk4_comparison/README.md) compares certified error and measured stepping time on the same equations and provides exact one-step examples where the accuracy ranking reverses.
- [Why S7 Gauss lost accuracy](rk4_comparison/LOSS_INVESTIGATION.md) isolates the stage stopping rule in the five numerical reversals, quantifies the pendulum's saddle-gap sensitivity, and records the stiff-equilibrium failure from reducing the rounding allowance.
- [Integration-rate precision limit](rk4_comparison/HIGH_RATE.md) shows where F64 Gauss and RK4 start losing precision on a harmonic oscillator while their exact-arithmetic updates continue to converge.
- [Arithmetic-width follow-up](rk4_comparison/ARITHMETIC_WIDTH.md) compares matched F64 and F128 kernels through 262,144 Hz and documents the current S7 Gauss type boundary.
- [Observation-rate follow-up](observation_rate_followup/README.md) separates integration-rate effects from errors caused by sparse observation of the same trajectories. It includes phase aliasing, missed radius peaks and pendulum crossing detection.
- [Gauss tolerance follow-up on Duffing and Stuart–Landau](nonlinear_accuracy_followup/README.md) gives certified phase and position or radius targets, minimum tested passing rates, and measured stepping costs, with a refined Duffing rate scan and plots.
- [Original run coverage](results/run-coverage.json) lists each S7 and native outcome, the model, rate, horizon, and peak sampled component errors where available. S7 rows retain their diagram and resolved schema hashes. The replay commands generate detailed manifests and raw hexadecimal traces under the ignored output directory.
- [Certified sampled comparisons](results/certified-comparisons.json) apply strict separation of error intervals. Out of 38 matched-position pairs, 3 favor S7, 5 favor the scalar control and 30 have no strict ordering. Equal complete scalar traces are reported separately as exact numeric ties. The certificate directory includes 94 single-trajectory records.
- The ignored output directory contains exact hexadecimal traces, input diagrams, failed boundaries and timing summaries. [Known limitations](KNOWN_NUMERICAL_LIMITATIONS.md)

## Reproduce

From the repository root, use a Python environment with the dependencies in the [requirements file](requirements.txt). The measurements used python-flint 0.9.0 (FLINT 3.6.0) and mpmath 1.3.0, with NumPy 2.5.5, SciPy 1.18.0 and Matplotlib 3.11.2. MATLAB/Simulink and Octave were unavailable, so their external replication remains pending.

    cmake -S s7l2 -B s7l2/build-numeric-research -G Ninja -DS7_BUILD_STUDIO=OFF -DCMAKE_BUILD_TYPE=Release
    cmake --build s7l2/build-numeric-research --parallel 5 --target s7observe s7core_local_conformance_smoke s7core_trapezoid_smoke s7core_coupled_integration_smoke s7tests_diagram_harness_smoke s7tests_linear_examples_smoke s7tests_gauss_predictions_smoke s7tests_nonlinear_pendulum_smoke s7tests_numerical_integration_research_smoke
    bash s7_numeric_correctness/build-trace.sh s7l2 s7l2/build-numeric-research

Quick CI and progression through the opt-in full matrix.

    python3 s7_numeric_correctness/run.py quick
    python3 s7_numeric_correctness/test_research.py
    python3 s7_numeric_correctness/run.py sweep
    python3 s7_numeric_correctness/run.py fault
    python3 s7_numeric_correctness/confirm.py
    python3 s7_numeric_correctness/controls.py --build-dir s7l2/build-numeric-research --s7-results s7_numeric_correctness/out --output s7_numeric_correctness/out
    python3 s7_numeric_correctness/certify_selected.py s7_numeric_correctness/out
    python3 s7_numeric_correctness/refinement.py --output s7_numeric_correctness/out/lifted-gauss-refinement.json
    python3 s7_numeric_correctness/timing.py --build-dir s7l2/build-numeric-research --s7-results s7_numeric_correctness/out --output s7_numeric_correctness/out/timing.json

The single-transition regression command returns 4 and emits failure metadata with completed step zero. The live baseline keeps the same fixture, so a later solver change can be tested against the published, reproducible failure.

    s7l2/build-numeric-research/s7-research-trace s7_numeric_correctness/fixtures/trapezoid_fault.s7diagram s7_numeric_correctness/fixtures/trapezoid_fault.probes.json 1

Regenerate the gallery from the local sweep results and execute the exact diagrams.

    python3 s7_numeric_correctness/plot.py --results s7_numeric_correctness/out --out /tmp/s7-nonlinear-gallery
    python3 s7_numeric_correctness/demonstrations.py check

Ten of the 11 selected existing CTests passed before and after the research. The shipped-example checker failed on both passes because 12 pre-existing example files lacked index links. Details are in the archived [baseline](results/baseline-ctest.txt) and [final](results/final-ctest.txt). Research fixtures passed their separate index, static layout and numeric checks.
