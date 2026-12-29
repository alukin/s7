# RC relaxation oscillator

This is the first hybrid-system case in the [study plan](../HYBRID_SYSTEMS.md).
The [manifest](relaxation.json) defines the two fixtures, the precision and
rate grid, and the timing and recurrence checks.
The [numerical results index](../../s7l2/docs/NUMERICAL_RESULTS_INDEX.md)
links the related release and step-response evidence.

## Graph and sample boundary

```text
capacitor x ──► Schmitt relay ──► [optional Delay] ──► u
     ▲                                                │
     └────────────── integrator ◄── u − x ◄───────────┘
```

At index `n`, the capacitor publishes `x[n]` at physical time `n / rate`.
The Schmitt relay selects the 0 V rail at or above the upper threshold and
the 1 V rail at or below the lower threshold. It retains its command inside
the band. The capacitor advances toward the applied rail with a time
constant of 1 s. The new voltage becomes visible at index `n + 1`, and
the optional delay advances the applied rail from command `n - 1` to
command `n` at the same boundary. Runtime reports completed step `n + 1`
for publication `n`.

The upper-tie fixture starts at 3/4 V with the high rail selected before
the first step. At 8 Hz, forward Euler gives the following exact trace.

| Index | Direct voltage | Delayed voltage | Relay command in both graphs | Direct rail | Delayed rail |
|---:|---:|---:|---:|---:|---:|
| 0 | 3/4 | 3/4 | 0 | 0 | 1 |
| 1 | 21/32 | 25/32 | 0 | 0 | 0 |

The lower-tie fixture starts at 1/4 V with the low rail selected. Its
command changes to 1 at index 0. At index 1, the direct graph publishes
11/32 V and the delayed graph publishes 7/32 V. The assertions also
exercise `2⁻⁸⁰` on each side of both ties. F64 rounds both perturbations
to the tie, and F128 distinguishes both sides. Changing the comparison
to strict or inserting a delay into the direct case changes these traces.

## References and error measures

For a constant rail `u`, the exact update is
`x(t+h) = u + (x(t) - u) exp(-h)`. Solving this equation for the threshold
gives each ideal crossing time. The symmetric oscillator has period
`2 ln(2)`. The asymmetric one has period `ln(5)`.

The sampled reference uses the same inclusive comparisons and applies the
given delay at the integer sample boundary. Its capacitor update uses the
independent scalar stability function for each integration method. The
reference checks the discrete rails exactly and bounds voltage differences
at every sample. The 2e-13 V F64 and 2e-29 V F128 budgets allow arithmetic
rounding in a contractive scalar update over this grid. A rail discrepancy
reports its index, voltages, thresholds and previous command.

The first applied-edge error is the sum of the analytic crossing-to-grid
offset, the numerical integrator's change in the sampled crossing index,
and the optional delay. The peak voltage error for a held rail is
measured by replaying the applied sequence against the analytic flow.
Event phase error pairs observed and ideal edges by ordinal position over
the 256 s run, and period bias averages complete two-edge cycles. The
10 ms target tests first-edge accuracy. The 8 Hz negative control must
miss this target and the 512 Hz symmetric case must meet it.

The one-way Gauss and RK4 propagation replay uses the same measured
delayed-trapezoid rail trace in both implementations. Those scores compare
propagation accuracy with the rail schedule held fixed. Their analytic
reference uses binary128 arithmetic and the closed-form flow. The reported
errors are empirical measurements at that precision.

## Reproduce

Run from `s7l2/` with a native Release tree and the usual S7 C++ dependencies.

```sh
evidence=$(mktemp -d)
bash ../s7_numeric_correctness/hybrid/run-relaxation.sh build "$evidence/relaxation"
```

The output directory contains the exact manifest, input hashes, environment,
build log, and JSON Lines results with rail-event indices. The initial
manifest is preserved in the first run's evidence directory. Its delayed
Gauss run stopped at validation. Manifest v2 retained the rejection and
added delayed trapezoid. Manifest v3 added the propagation replay and
the compact rail traces.

## Results — 2026-12-29

Fedora 45 x86-64, GCC 16.2.1, Release. The runtime sources were at
`97c16da` with local step-response tests and this study in the working
tree. The 80 numerical runs each completed at least 113 full cycles and
agreed with the sampled rail reference at every publication. Reverse
declaration order reproduced all S7 publications. Maximum voltage
deviations from the closed-loop discrete references were `1.58e-15 V`
in F64 and `3.85e-34 V` in F128.

Direct Gauss relay feedback was rejected because its stages would
reevaluate the history-dependent relay. All 16 delayed Gauss configurations
were rejected because the feedback cycle crosses from the Gauss state
through the delay into a different numerical policy. The validator's
suggested one-sample boundary works for the tested trapezoid loop. The
Gauss result concerns this particular closed-loop graph.

Delayed trapezoid and delayed RK4 switched at exactly the same sample
indices in all 16 matched runs, despite having different propagation
errors. At 512 Hz in the symmetric F128 case, both first applied edges
arrived 2.165 ms after the ideal crossing. Sampling contributed 0.212 ms
and the configured delay contributed 1.953 ms. The propagation contribution
to the edge index was zero. At 8 Hz in the asymmetric
case, direct Euler reached the first threshold one sample earlier than
the exact sampled flow, advancing the edge by 125 ms.

In the symmetric case at 512 Hz, F128 RK4 without the delay accumulated
up to 0.0783 s of paired phase error. The delayed version accumulated up
to 1.510 s, with an average period bias of 8.237 ms. These errors compare
with the ideal asynchronous oscillator and include the sampled switching
policy.

The held-rail replay at 512 Hz produced the following maximum F128
capacitor voltage errors against the exact flow.

| Fixture | Gauss | RK4 |
|---|---:|---:|
| Symmetric | 4.67e-15 V | 2.81e-14 V |
| Asymmetric | 4.63e-15 V | 2.78e-14 V |

The run ledger is at `/tmp/s7-step-feedback.Edcatg6t/` on the development
host. `run/` retains the first failed validation and manifest v1.
`run-v2/`, `run-v3/` and `rerun-v3/` contain the later matrices.
The v3 result files are byte-identical.
`regression-ctest.xml` records the passing step-response, control-element,
coupled-integration and trapezoid tests. The next planned hybrid case is
the [PWM buck converter](../HYBRID_SYSTEMS.md#h02--pwm-buck-converter).
