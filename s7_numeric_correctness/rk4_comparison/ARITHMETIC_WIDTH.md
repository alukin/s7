# Arithmetic width and the integration-rate limit

Changing only the arithmetic format moved the harmonic oscillator's measured accuracy limit. With matched native kernels, **F64 Gauss and RK4 had their lowest errors at 2,048 Hz** on the tested grid. In **F128**, both errors kept falling by about **16× per doubling through 262,144 Hz**, the highest tested rate. The current production S7 Gauss element uses F64. The F128 results below come from independent native controls. [Frozen plan](width_plan.json) · [Certified results](results/width.json)

| Integration rate | Gauss F64 | Gauss F128 | RK4 F64 | RK4 F128 |
| ---: | ---: | ---: | ---: | ---: |
| 512 Hz | 8.10×10⁻¹⁴ | 8.08×10⁻¹⁴ | 4.86×10⁻¹³ | 4.85×10⁻¹³ |
| 2,048 Hz | 3.03×10⁻¹⁵ | 3.16×10⁻¹⁶ | 3.62×10⁻¹⁵ | 1.89×10⁻¹⁵ |
| 4,096 Hz | 5.74×10⁻¹⁵ | 1.97×10⁻¹⁷ | 5.63×10⁻¹⁵ | 1.18×10⁻¹⁶ |
| 65,536 Hz | 2.14×10⁻¹⁴ | 3.01×10⁻²² | 2.15×10⁻¹⁴ | 1.81×10⁻²¹ |
| 262,144 Hz | 6.97×10⁻¹⁴ | 1.18×10⁻²⁴ | 7.01×10⁻¹⁴ | 7.06×10⁻²⁴ |

![Error versus integration rate for the same Gauss and RK4 recurrences in F64 and F128](figures/arithmetic-width.png)

The left plot shows the maximum Euclidean state error against the analytic solution. The right compares each finite-precision trajectory with the exact-arithmetic trajectory of its own method. At 262,144 Hz, the F128 implementation differences were **6.15×10⁻³² for Gauss** and **4.80×10⁻³² for RK4**. Truncation still dominated the physical errors at that rate. [Editable plot](figures/arithmetic-width.svg)

## What the change establishes

The four-unit oscillator, initial state, integration rates, recurrence, and operation order were identical within each F64/F128 pair. The native Gauss kernel uses the algebraic two-stage Gauss update for this linear system. It forms the increment \(R(ih)-1\) directly and adds it to the state. RK4 evaluates all four classical stages. We used 53-bit and 113-bit mantissae respectively, with floating-point contraction disabled for both builds. F64 RK4 reproduced both sets of certificates from the earlier high-rate experiment at every shared rate.

The scoring used \(e^{it}\) for the analytic trajectory and the exact-arithmetic amplification factors from the [preceding study](HIGH_RATE.md#analytic-and-discrete-references). It scored every integration step of all 40 trajectories using outward-rounded Arb enclosures. Binary128 values were read as exact dyadic numbers from their stored bits. Decoder tests cover a bit below binary64 resolution, signed values, the smallest binary128 subnormal, and a nonfinite value.

The production Gauss solver has fixed F64 ports and F64 stage storage. A harmonic diagram with an F128 gain in its Gauss derivative path was rejected at validation with an F64/F128 port conflict. A mixed-width connection would have to preserve F64 at the Gauss region boundary today. An S7 F128 comparison requires an F128 Gauss region, including its stage solve, tableau constants, residuals and stopping tolerances. [Saved boundary fixture](fixtures/harmonic-f128-boundary.s7diagram) · [S7 Gauss signal types](../../s7l2/s7core/include/s7/elements.hpp#L667)

## Reproduce

Use the headless Release build and the [research dependencies](../requirements.txt). The independent control requires a compiler with native binary128 support through `<stdfloat>`. From the repository root:

    python3 s7_numeric_correctness/rk4_comparison/width.py
    python3 s7_numeric_correctness/rk4_comparison/test_width.py
    cp s7_numeric_correctness/out/rk4-comparison/width/width.json s7_numeric_correctness/rk4_comparison/results/
    python3 s7_numeric_correctness/rk4_comparison/plot.py

The output includes the binary trace hashes and the S7 validation result. The saved compact data regenerate the plot.
