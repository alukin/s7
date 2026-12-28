# Pendulum accuracy versus sampling frequency

The 10 Hz false rotation is a discretization effect. The real-arithmetic implicit trapezoid trajectory crosses the saddle between **4.5 and 4.6 model time units** and records 11 positive sampled crossings by time 100. The analytic trajectory reverses at 7.48934 and stays below the saddle on that encounter. The 256-bit and 384-bit runs give the same first crossing bracket. An independent 105-digit Picard replay also agrees. This follows the earlier [rounding-cycle recovery experiment](../trapezoid_followup/README.md).

![Angle and velocity near the first false crossing](figures/first-false-crossing.png)

The shaded band is the pair of consecutive samples on opposite sides of π. The dotted line marks the analytic turning time. At time 4.6, the discrete angle is 3.143019524 rad and the analytic angle is 3.101262091 rad. Over the full run, the maximum sampled angle error is 64.5294243 rad, while the bound on rounding and solve error in the high-precision discrete trace is below 4.8×10⁻³³ in state infinity norm. [Figure SVG](figures/first-false-crossing.svg) · [Crossing and enclosure certificate](results/pilot.json)

## How accuracy changes with frequency

The step rate in this study sets the integrator step \(h=1/f_s\). Increasing only the observation rate changes which samples are visible. The study scores the exact physical grid \(n/f_s\), with the represented F64 value of \(h\) held fixed when comparing the production and real-arithmetic discrete updates.

![Step-rate dependence of regime, error, and equal-target cost](figures/frequency-accuracy-cost.png)

Over the first two time units, doubling the rate cuts direct trapezoid's angle error by about **4×** and lifted Gauss's by about **16×** on the coarse grids, as expected for second- and fourth-order methods. The first 100 time units tell a different story. At 183 Hz, direct trapezoid stays in libration for the central below-threshold launch, yet its maximum sampled angle error remains **6.278 rad**. Its F64 samples differ from the high-precision solution of the same update by at most 5.70×10⁻⁷ rad. Small arithmetic effects near the saddle can matter, but they are far below the physical-model error in this run.

Lifted Gauss's long-horizon F64 error improves to 6.31×10⁻⁸ rad at 80 Hz, then rises to 1.37×10⁻⁶ at 160 Hz and 7.20×10⁻⁶ at 320 Hz. The independent 55-digit Gauss control gives 1.69×10⁻⁸, 1.06×10⁻⁹ and 6.62×10⁻¹¹ rad at the same rates, a roughly 16-fold reduction per doubling. The F64 trajectory improves again at 640 and 1,280 Hz. These controls establish that the nonmonotone F64 behavior is outside the exact-tableau truncation trend. The study leaves the respective contributions of floating-point arithmetic and the production stage-solve stopping rule unresolved. [Frequency and accuracy figure SVG](figures/frequency-accuracy-cost.svg) · [Enclosed error by rate](results/precision.json) · [55-digit Gauss controls](results/gauss-high-precision.json)

The [stage-tolerance follow-up](../gauss_tolerance_followup/README.md) holds the graph and F64 arithmetic fixed and measures how much a tighter stopping rule improves the 80, 160, and 320 Hz runs.

## Why the trapezoid regime changes

Write \(H=v^2/2+1-\cos q\). The two trapezoid update equations give the **exact** discrete energy increment

$$
H_{n+1}-H_n
=\cos q_n-\cos q_{n+1}
-\frac{q_{n+1}-q_n}{2}\bigl(\sin q_n+\sin q_{n+1}\bigr)
=2\sin m\,(\sin d-d\cos d),
$$

where \(m=(q_n+q_{n+1})/2\) and \(d=(q_{n+1}-q_n)/2\). On an increasing segment with its midpoint between 0 and π, this adds energy. Expanding the last expression gives \(h^3 v^3\sin q/12\) at leading order. The leading correction \(h^2v^4/48\) cancels that drift in a modified energy. With \(v_0\) near 2 at the bottom, the correction starts near \(h^2/3\) and vanishes at the saddle. Balancing it against the launch energy deficit gives \(f_s\approx1/\sqrt{3|\Delta E|}\). This is a leading-order estimate. The measured boundaries below come from enclosed discrete trajectories. [General background on modified equations](https://www.hairer.org/papers/gni.pdf#page=20)

| Below-threshold launch | Last tested false rotation | First tested libration | Leading rate estimate | Model time tested |
| ---: | ---: | ---: | ---: | ---: |
| ΔE ≈ −10⁻³ | 18 Hz | 19 Hz | 18.26 Hz | 30 |
| ΔE ≈ −10⁻⁵ | 182 Hz | 183 Hz | 182.57 Hz | 100 |
| ΔE ≈ −10⁻⁷ | 1,825 Hz | 1,826 Hz | 1,825.74 Hz | 20 |

The 56 predeclared regime runs cover both signs of the launch offset. The additional 19 Hz confirmation fills the single integer gap between the initial 18 and 20 Hz results. Every above-threshold launch remained positively rotating on its sampled grid. The table brackets the observed change on these grids and horizons. It does not certify interpolation between tested rates or unobserved behavior between samples. [Regime grid](results/regime.json) · [19 Hz confirmation](results/boundary-confirmation.json)

## Measured cost at the same accuracy requirement

The comparison required certified maximum sampled angle error ≤0.1 rad and the exact number of directional saddle crossings over 100 model time units. The table shows the lowest passing rate on each tested grid. Direct trapezoid had already recovered the right regime at several lower rates, but those runs missed the angle target.

| Launch | S7 method | Lowest tested passing rate | Certified angle error upper bound | Median stepping time |
| --- | --- | ---: | ---: | ---: |
| Below | Direct trapezoid | 2,048 Hz | 0.09573 rad | 40.17 ms |
| Below | Lifted Gauss | 5 Hz | 0.001096 rad | 0.936 ms |
| Above | Direct trapezoid | 2,048 Hz | 0.09499 rad | 41.47 ms |
| Above | Lifted Gauss | 5 Hz | 0.0007585 rad | 0.911 ms |

Lifted Gauss met the common requirement about **43× faster below** and **46× faster above** in these native headless runs. Each case used two warm-ups and 11 timed runs pinned to CPU 2 on the Ryzen 7 4700U host. The timing loop excluded compilation, observation and trace I/O. A post-run probe checked the endpoint against the certified trace. The comparison combines two numerical methods and two representations, so the ratios describe the tested configurations. [Certified grid scan](results/accuracy-scan.json) · [All timing repetitions and ranges](results/timing.json)

The midpoint recovery remains a targeted solver improvement. Its value is recovering a discrete endpoint that already meets the solver tolerance. For near-separatrix prediction, the deciding evidence is the tested regime and trajectory error at the chosen step rate. Keep those separate when qualifying a recovery change.

## Evidence and replay

The real trapezoid replay eliminates \(v_{n+1}\), solves a monotone scalar equation for \(q_{n+1}\), and checks the coupled residual with outward-rounded Arb arithmetic. If \(e_n\) is the incoming state error bound, \(a=h/2\), and \(\rho_n\) encloses the residual in infinity norm, then

$$
e_{n+1}\leq\frac{(1+a)e_n+\rho_n}{1-a}.
$$

The sine derivative bound makes this inequality valid for the tested steps. The crossing and error certificates include that global bound at each scored sample. Here *libration* means no sampled odd-π band changes and a negative-velocity sample after the positive launch. *Positive rotation* means at least one positive crossing, no negative crossing, and positive velocity at every publication. The S7 cost grid independently scores the exact represented publications against the analytic solution.

Use the existing scientific Python environment and a Release headless build from the repository root. The [regime and cost plan](plan.json) and [frequency study plan](precision-plan.json) record the grids and acceptance criteria. Full hexadecimal F64 traces and the pilot's exact dyadic centers live under the ignored output directory. The compact results above are sufficient to reproduce both figures.

    bash s7_numeric_correctness/build-trace.sh s7l2 s7l2/build-numeric-research
    python3 s7_numeric_correctness/separatrix_followup/solve.py
    python3 s7_numeric_correctness/separatrix_followup/solve.py --boundary-check
    python3 s7_numeric_correctness/separatrix_followup/cost.py scan
    python3 s7_numeric_correctness/separatrix_followup/precision.py
    python3 s7_numeric_correctness/separatrix_followup/cost.py measure --cpu 2
    python3 s7_numeric_correctness/refinement.py --rate 80 --output s7_numeric_correctness/out/separatrix-followup/gauss-high-precision-80.json
    python3 s7_numeric_correctness/refinement.py --rate 320 --output s7_numeric_correctness/out/separatrix-followup/gauss-high-precision-320.json
    python3 s7_numeric_correctness/separatrix_followup/plot.py --from-run s7_numeric_correctness/out/separatrix-followup

To redraw from committed-size result files, run only the plot command without the refresh option. The earlier 160 Hz Gauss control is retained in the [original results](../results/lifted-gauss-refinement.json).
