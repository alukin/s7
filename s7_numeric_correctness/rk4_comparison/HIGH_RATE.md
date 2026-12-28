# When a higher integration rate gives worse precision

**Yes.** For the four-unit harmonic-oscillator run, both production S7 Gauss and classical RK4 reached their best F64 result at **2,048 Hz** on the tested grid. At **65,536 Hz**, the error was **7.6 times larger** for S7 Gauss and **5.9 times larger** for RK4. The exact-arithmetic versions of both methods kept improving at every rate in the sweep. Every integration step was scored. [Frozen plan](high_rate_plan.json) · [All 42 runs and error bounds](results/high-rate.json)

![The harmonic oscillator error stops falling in F64 while the exact-arithmetic truncation error continues falling](figures/high-rate.png)

The left panel compares each trajectory with the analytic solution. The right panel compares the F64 trajectory with the exact-arithmetic trajectory of its own method. [Editable figure](figures/high-rate.svg)

| Integration rate | Production S7 Gauss F64 | Classical RK4 F64 | Exact-arithmetic Gauss | Exact-arithmetic RK4 |
| ---: | ---: | ---: | ---: | ---: |
| 128 Hz | 2.07×10⁻¹¹ | 1.24×10⁻¹⁰ | 2.07×10⁻¹¹ | 1.24×10⁻¹⁰ |
| 512 Hz | 8.03×10⁻¹⁴ | 4.86×10⁻¹³ | 8.08×10⁻¹⁴ | 4.85×10⁻¹³ |
| 1,024 Hz | 6.89×10⁻¹⁵ | 3.02×10⁻¹⁴ | 5.05×10⁻¹⁵ | 3.03×10⁻¹⁴ |
| 2,048 Hz | 2.83×10⁻¹⁵ | 3.62×10⁻¹⁵ | 3.16×10⁻¹⁶ | 1.89×10⁻¹⁵ |
| 4,096 Hz | 5.63×10⁻¹⁵ | 5.63×10⁻¹⁵ | 1.97×10⁻¹⁷ | 1.18×10⁻¹⁶ |
| 16,384 Hz | 1.60×10⁻¹⁴ | 1.58×10⁻¹⁴ | 7.71×10⁻²⁰ | 4.63×10⁻¹⁹ |
| 32,768 Hz | 1.17×10⁻¹⁴ | 1.15×10⁻¹⁴ | 4.82×10⁻²¹ | 2.89×10⁻²⁰ |
| 65,536 Hz | 2.15×10⁻¹⁴ | 2.15×10⁻¹⁴ | 3.01×10⁻²² | 1.81×10⁻²¹ |

## What sets the useful rate

For these fourth-order methods, halving the step size reduces the leading global truncation error by about 16× over a fixed horizon. A higher rate also increases the number of F64 updates. When the errors from those updates reach the scale of truncation error, their accumulation and cancellation determine the measured error. The dip at 32,768 Hz illustrates why the resulting F64 curve can fluctuate.

On the harmonic oscillator, tightening the S7 stage tolerances from 10⁻¹³ to 10⁻¹⁵ while keeping the rounding term moved some coarse-grid states closer to exact-arithmetic Gauss. From 256 Hz through 65,536 Hz the two S7 builds published bit-identical trajectories. At 65,536 Hz the S7 trajectory differed from its exact-arithmetic Gauss counterpart by about 2.15×10⁻¹⁴, while exact-arithmetic Gauss differed from the physical solution by only 3.01×10⁻²². The explicit RK4 control showed the same high-rate behavior without an implicit stage solve.

The useful rate depends on the equations, state scale, horizon, integrator, and arithmetic. The near-separatrix pendulum reached its sensitive region far earlier. Its production S7 angle error increased from 6.31×10⁻⁸ rad at 80 Hz to 7.20×10⁻⁶ rad at 320 Hz. At 320 Hz, tightening the stage tolerances to 10⁻¹⁵ brought that case down to 4.08×10⁻⁸ rad. Stage-solve accuracy helped there, while the oscillator sweep showed a regime where tightening those settings gave the same trajectory. [Pendulum tolerance evidence](../gauss_tolerance_followup/README.md)

The [arithmetic-width follow-up](ARITHMETIC_WIDTH.md) varied only the native arithmetic format. Both F128 controls continued fourth-order convergence through 262,144 Hz, and the saved fixture shows the current S7 Gauss F64 type boundary.

## Analytic and discrete references

We solve \(x'=-y,\ y'=x\), starting at \((1,0)\). The physical reference is \(w(t)=x(t)+iy(t)=e^{it}\). For \(z=ih\), the exact-arithmetic one-step factors are

\[
R_{\mathrm{RK4}}(z)=1+z+z^2/2+z^3/6+z^4/24,
\qquad
R_{\mathrm{Gauss}}(z)=\frac{1+z/2+z^2/12}{1-z/2+z^2/12}.
\]

The exact-arithmetic numerical reference at step \(n\) is \(R(z)^n\). The tested rates are powers of two, so the step size is representable exactly in F64. Arb encloses the analytic and exact-arithmetic trajectories at each step using 192-bit working precision. Direct endpoint evaluations with the exponential and powers of the amplification factors also agree with the recurrence enclosures. The reported metric is the maximum sampled Euclidean state error. All rates completed for all three F64 configurations.

## Reproduce

Use the headless build, [isolated Gauss libraries](../gauss_tolerance_followup/README.md#reproduce-and-inspect), and [Python dependencies](../requirements.txt). The high-rate script builds a separate native control using the Release configuration. From the repository root:

    python3 s7_numeric_correctness/rk4_comparison/high_rate.py
    cp s7_numeric_correctness/out/rk4-comparison/high-rate/high-rate.json s7_numeric_correctness/rk4_comparison/results/
    python3 s7_numeric_correctness/rk4_comparison/plot.py

The plot can also be regenerated directly from the saved results. [Nonlinear method comparison](README.md)
