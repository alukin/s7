# Integration rate and observation rate in S7

Changing the integration rate changes the numerical trajectory. Changing the observation rate can change the reported precision even when the trajectory is identical. In the tested 640 Hz Stuart–Landau run, a 10 Hz observation grid reported a maximum radius error of **9.02×10⁻¹⁰**. Observing every integration step found **1.15×10⁻⁸**, about **12.7 times larger**. On the same trajectory, a 1 Hz phase observer missed all **50 turns**. [Frozen plan](plan.json) · [Certified results](results.json)

![Four panels showing the effect of observation rate on reconstructed Duffing phase, Stuart–Landau radius and phase, and first detection of a false pendulum rotation](figures/observation-effects.png)

The Duffing and Stuart–Landau panels use unchanged 640 Hz trajectories. The Stuart–Landau radius shading spans all observation-grid offsets available on the integration grid. The pendulum panel uses the unchanged 10 Hz trapezoid trajectory. [Editable figure](figures/observation-effects.svg)

## Vary integration rate at a fixed 10 Hz observation rate

With all trajectories evaluated at the same timestamps, increasing the integration rate materially lowered error. The Stuart–Landau phase column uses fine-grid winding to resolve phase and then scores it at the retained observation times.

| Integration rate | Duffing amplitude 0.25, maximum position error divided by amplitude | Stuart–Landau, maximum phase error (rad) |
| ---: | ---: | ---: |
| 40 Hz | 1.34×10⁻⁷ | 1.68×10⁻⁴ |
| 160 Hz | 1.64×10⁻⁹ | 8.26×10⁻⁷ |
| 640 Hz | 6.33×10⁻¹² | 3.30×10⁻⁹ |

## Vary observation rate at a fixed 640 Hz integration rate

**Duffing phase reconstruction can dominate the error.** For amplitude 0.25, sampled position error stayed near 6.34×10⁻¹² from 1 to 640 Hz. At 10 Hz the reconstructed crossing phase error was 1.87×10⁻⁹ rad, with a 1.86×10⁻⁹ rad reconstruction error when the same observer received exact analytic samples. At 20 Hz the reconstructed phase error was 6.33×10⁻¹¹ rad, and at full cadence it reached 6.39×10⁻¹² rad. For amplitude 4, observing at 1 Hz yielded only 88 downward sign brackets out of 113 analytic crossings. At 2 Hz the count matched but some brackets failed the monotonicity certificate. The first tested rate that certified every crossing for that launch was 5 Hz.

**Radius peaks can fall between observer samples.** For Stuart–Landau with a = 8 and initial radius 2, the aligned 10 Hz observations would pass a radius budget of 10⁻⁹ on their own. The full-rate scan exceeds that budget. At 10 Hz, shifting the observation grid by an integer number of integration steps gave maxima ranging from 9.02×10⁻¹⁰ to 1.15×10⁻⁸. Across all offsets, 160 Hz was the first tested rate whose reported maximum captured at least 90% of the full-grid maximum.

**Small visible phase increments can hide full turns.** At 1 Hz, the Stuart–Landau observer saw nearly the same angle each second. The measured principal-angle increments all passed the 0.9π margin, while the full-grid increments revealed one missed turn in every interval. The 2 Hz observation grid missed one turn over the run and exceeded the phase margin in every interval. All tested observation rates of 5 Hz or higher matched the winding from the dense samples across the three integration rates. That threshold applies to this roughly 1 Hz oscillator and the tested grids.

| Stuart–Landau observation rate | Maximum radius error | Maximum phase error from retained samples alone | Missed turns over 50 model time units |
| ---: | ---: | ---: | ---: |
| 1 Hz | 3.23×10⁻¹¹ | 314 rad | 50 |
| 2 Hz | 3.23×10⁻¹¹ | 6.28 rad | 1 |
| 5 Hz | 1.28×10⁻¹⁰ | 3.30×10⁻⁹ rad | 0 |
| 10 Hz | 9.02×10⁻¹⁰ | 3.30×10⁻⁹ rad | 0 |
| 640 Hz | 1.15×10⁻⁸ | 3.30×10⁻⁹ rad | 0 |

## Pendulum false-rotation check

The certified real-arithmetic trapezoid trace had 11 positive odd-π band changes, against zero in the analytic solution. All tested observers at 1, 2, 5 and 10 Hz retained all 11 apparent crossings and the same maximum angle error, about 64.53 rad. Observing at 1 or 2 Hz delayed first detection from t = 4.6 to t = 5.0. The persistent regime error remained visible even on the sparsest tested grid. [Trapezoid trajectory certificate](../separatrix_followup/README.md)

## Reproduce

The study rescored 72 oscillator observation grids from nine existing S7 F64 production Gauss trajectories, plus four observation grids from the saved pendulum enclosure. Each observation grid retains a subset of the original samples at exact rational grid times. The study introduces no filtering and measures errors over the saved horizons. Arb computes outward-rounded bounds at 160-bit working precision. Full-rate reruns reproduced the previous Duffing and Stuart–Landau radius certificates exactly, and the independent full-rate phase enclosures overlap. The source trajectory digests are stored in the results.

From the repository root, use the [research dependencies](../requirements.txt). The scorer reads the raw traces produced by the [nonlinear accuracy sweep](../nonlinear_accuracy_followup/README.md#reproduce) and [real-arithmetic pendulum replay](../separatrix_followup/README.md).

    python3 s7_numeric_correctness/observation_rate_followup/score.py
    python3 s7_numeric_correctness/observation_rate_followup/test_score.py
    python3 s7_numeric_correctness/observation_rate_followup/plot.py

The plot can be rebuilt directly from the saved results. For a measured-error budget, use the full-rate samples as the validation baseline and qualify any reduced observation cadence against the observables and sample alignment that matter to the run.
