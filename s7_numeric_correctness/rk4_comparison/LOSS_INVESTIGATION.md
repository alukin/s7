# Why production S7 Gauss lost accuracy to RK4

**The stage solver stopped early enough to erase Gauss’s smaller discretization error.** On the five nonlinear cases where production S7 Gauss lost to RK4 on the same equations and at the same step rate, tightening only the stage stopping tolerance reversed every loss. An independent binary128 solve of the same discrete Gauss equations gave smaller errors still. The observed loss comes from the F64 stage solve in these runs. [Frozen plan](loss_plan.json) · [Certified errors and iteration counts](results/losses.json)

| Matched equations and rate | Production S7, 10⁻¹³ | S7, 10⁻¹⁵ | S7, 10⁻¹⁶ | Same-equation RK4 | Binary128 Gauss control |
| --- | ---: | ---: | ---: | ---: | ---: |
| Duffing A = 1, 640 Hz | 1.83×10⁻¹⁰ | 4.34×10⁻¹¹ | 3.59×10⁻¹¹ | 9.24×10⁻¹¹ | 1.88×10⁻¹¹ |
| Pendulum below, 320 Hz | 7.20×10⁻⁶ | 4.08×10⁻⁸ | 1.29×10⁻⁸ | 5.30×10⁻⁶ | 6.62×10⁻¹¹ |
| Pendulum above, 320 Hz | 7.25×10⁻⁶ | 3.37×10⁻⁸ | 3.11×10⁻⁹ | 5.30×10⁻⁶ | 4.58×10⁻¹¹ |
| Pendulum below, 640 Hz | 6.79×10⁻⁷ | 3.87×10⁻⁷ | 1.19×10⁻⁷ | 3.02×10⁻⁷ | 4.13×10⁻¹² |
| Pendulum above, 640 Hz | 6.75×10⁻⁷ | 3.59×10⁻⁷ | 1.17×10⁻⁷ | 3.17×10⁻⁷ | 2.86×10⁻¹² |

Duffing uses the larger of the normalized sampled position error and the reconstructed phase error. Pendulum values are maximum sampled angle error in radians. All pendulum tolerance variants kept the analytic sampled regime. Stage tolerances in the table refer to equal absolute and relative settings, with a fixed rounding allowance of 16ε.

![The five matched-rate accuracy reversals and the effect of the rounding allowance](figures/gauss-loss-investigation.png)

On the left, values below 1 beat RK4 on the same equations. On the right, the comparison is with direct two-state pendulum RK4. [Editable figure](figures/gauss-loss-investigation.svg)

## How an accepted stage error becomes a trajectory error

The S7 Gauss solver terminates when its stage derivative residual falls below a bound of the form \((\mathrm{atol} + (\mathrm{rtol}+16\epsilon)M)/h\). For Duffing at 640 Hz, production accepted the stages after one Newton iteration at all 128,001 publications. The 10⁻¹⁵ setting took a second iteration at 45,258 of them and reduced the measured error by 4.2×. The exact step size and Gauss coefficients were held fixed.

In the lifted pendulum, the energy \(H=v^2/2-c\) and the radius \(R=\sqrt{s^2+c^2}\) are constant in the analytic dynamics. The saddle has energy \(R\), making \(D=H-R\) the signed gap to the separatrix. The two-stage Gauss tableau preserves quadratic invariants in exact arithmetic when its stages satisfy the equations. An accepted nonzero stage residual can change those invariants, shifting the numerical saddle gap and the later phase. To leading order in the exact tableau identities, the defect of a quadratic invariant \(I\) contains \(h\sum_i b_i \nabla I(Y_i)\cdot[k_i-f(Y_i)]\). This links the stage residual directly to invariant drift.

For both 320 Hz production launches, by \(t=2\) the saddle gap had moved by about **−6.2×10⁻¹²**. In a separate sensitivity control, I substituted only that measured gap into the analytic solution, keeping the nominal restoring strength and the bottom-launch phase. The resulting angle trajectory differed from the production S7 trajectory by just **2.5% to 4.8%** of the original maximum error across the four 320 Hz and 640 Hz production pendulum runs. This accounts for most of the error's shape and magnitude through the saddle-gap drift. [Analytic sensitivity results](results/saddle-sensitivity.json)

Independent stage-position Picard controls at 16 and 24 iterations gave identical binary128 states on all five trajectories. Substituting the mathematically exact Gauss tableau changed the position or angle by at most 1.65×10⁻²⁰. Substituting the exact rational step for the represented F64 step changed it by at most 1.35×10⁻¹⁴. Both effects were far smaller than the observed production gap. The binary128 trajectories are converged numerical controls. Their errors against the analytic solution were scored with Arb enclosures.

## What remains against direct RK4 at 640 Hz

At the same 640 Hz step, direct RK4 was 3.9× more accurate below the separatrix and 7.2× more accurate above it than RK4 on the four-state lift. This made it a stronger comparison than same-equation RK4. The 10⁻¹⁶ S7 treatment with a 16ε allowance beat lifted RK4 on both launches and still lost to direct RK4. I then held 10⁻¹⁶ fixed and varied only the rounding multiplier.

| Rounding allowance | Lifted S7 error below | Lifted S7 error above | Saved large-state fixture |
| ---: | ---: | ---: | --- |
| 16ε | 1.19×10⁻⁷ rad | 1.17×10⁻⁷ rad | Pass |
| 8ε | 1.61×10⁻⁷ rad | 1.82×10⁻⁷ rad | Pass |
| 4ε | 1.28×10⁻⁷ rad | 1.45×10⁻⁷ rad | Pass |
| 2ε | 8.29×10⁻⁸ rad | 9.04×10⁻⁸ rad | Line-search failure |
| 1ε | **1.44×10⁻⁸ rad** | **1.49×10⁻⁸ rad** | Line-search failure |
| Direct RK4 | 7.74×10⁻⁸ rad | 4.40×10⁻⁸ rad | — |

The 1ε treatment beat direct RK4 on both launches and exposed a failure in the saved stiff-equilibrium case with a state near 10⁶. The order across the intermediate allowances was nonmonotone. This is a concrete accuracy-versus-convergence tradeoff in the stage acceptance rule. [Floor-only sweep and failure diagnostics](results/floor-sweep.json)

## Other reported losses

The audit covered the 28 published cases in which S7 lost to the independent native implementation of the same Gauss tableau. Eighteen of the original gaps were under 5% relative. Holding the rounding allowance fixed and tightening the stopping tolerance improved S7's error in 24 cases. Six then beat native Gauss, and 22 still had higher error. The two implementations use different stage variables and stopping rules, so the audit records the remaining differences without attributing them to a single operation. [Matched-Gauss audit](results/matched-gauss-losses.json)

The [exact polynomial counterexample](README.md#exact-one-step-comparison) has a different cause. The one-step RK4 quadrature integrates that particular polynomial exactly, while the Gauss quadrature has an error of 1/216 even in exact arithmetic.

## Reproduce

The accuracy tests use the existing headless build, the [isolated tolerance libraries](../gauss_tolerance_followup/README.md#reproduce-and-inspect), and the [Python research dependencies](../requirements.txt). The floor experiment builds isolated copies of the runtime translation unit. From the repository root:

    study=s7_numeric_correctness/rk4_comparison
    raw=s7_numeric_correctness/out/rk4-comparison
    python3 "$study/investigate_losses.py"
    python3 "$study/loss_followups.py" audit
    python3 s7_numeric_correctness/gauss_tolerance_followup/build_variants.py --plan "$study/loss_floor_plan.json" --out "$raw/loss-floors/builds"
    python3 "$study/loss_followups.py" floor
    python3 "$study/loss_separatrix.py"
    cp "$raw/losses/"{losses,floor-sweep,matched-gauss-losses,saddle-sensitivity}.json "$study/results/"
    python3 "$study/plot.py"

The compact results regenerate the figure directly. [Floor build hashes](results/floor-builds.json) · [Saved stiff-equilibrium fixture](../gauss_tolerance_followup/fixtures/large-state.s7diagram)
