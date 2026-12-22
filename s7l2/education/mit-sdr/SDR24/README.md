# SDR24 · Compare independent receiver clocks

Open [the clock comparison](compare.s7diagram), open **Aligned power** and run the 0.2 s profile. Both inputs replay files at a nominal 48 kHz. Their original sample coordinates differ. The graph exports paired powers to **power.wav** and the real and imaginary parts of conj(A) × B to **cross.wav**. The files contain 9,600 stereo PCM16 pairs. Each product or power is scaled by 32768 on export.

1. Observe **power error**, the difference between B's power and A's power delayed by 12 samples. Change **A delay (samples)** to 32, save a copy and reopen it. The error grows. The display delay affects only the scope. Both exported measurements use the original delivered indices.
2. Run the measurement on those exports. The signed lag at frame zero is about +10 samples and grows with index. One fixed delay cannot align the entire record. The second command adds the generated frame-zero timestamps to the same observation.

```sh
python3 check_clocks.py --measure
python3 check_clocks.py --measure --epochs synthetic_epochs.json
```

## What the two receivers sample

The common stimulus is a 3 kHz complex tone with a seeded, smoothly changing amplitude. Receiver A samples it on the reference clock. Receiver B's coordinate for delivered index n is u = (n − d)/s + j, where s = 1 + 400 × 10⁻⁶, d = 10 samples and j is a seeded Gaussian timing displacement per 480-sample block (standard deviation 0.22 reference samples). B also has +25 Hz carrier offset and 0.7 rad initial phase. Both streams are independently quantized to signed PCM16. This block displacement models sample timing and introduces phase steps at block boundaries. Host delivery jitter is outside the model.

The [estimator](check_clocks.py) uses 20 nonoverlapping blocks. It cross-correlates the central 400 B power samples with A at lags from −32 through +32, subtracting each window’s local mean and normalizing by its energy. It rejects boundary peaks and peak correlations below 0.85. A parabola through the peak and its two neighbors estimates fractional lag. Fitting lag against block center gives the intercept and slope. B's relative rate error in ppm is (1/(1−slope) − 1) × 10⁶. The residual standard deviation estimates timing jitter. The reported slope and intercept standard errors assume independent block errors around a linear trend. Correlated jitter and unreported frame loss invalidate that uncertainty model.

The cross-product phase increment within each block gives the apparent beat frequency. Correcting it for the fitted clock ratio separates carrier offset from sample-rate error for this known pilot. The mean unit phasor magnitude measures phase consistency over the finite record. After removing the fitted lag and offset, its angle estimates the constant phase in this model.

| Generated input | Measured clock error ± one standard error | Carrier offset | Corrected phase consistency |
| --- | --- | --- | --- |
| +400 ppm, +25 Hz | +397.7 ± 15.4 ppm | +24.992 Hz | 0.99999 |
| −650 ppm, −48 Hz | −648.3 ± 11.0 ppm | −47.995 Hz | 0.99998 |
| Common clock, zero CFO | +0.025 ± 0.123 ppm | −0.001 Hz | >0.99999 |
| +400 ppm, independent carrier phase per block | +397.7 ± 15.4 ppm | +24.993 Hz | 0.39707 |
| Independent amplitude pilots | No common timing feature passed | — | — |

## Time provenance and physical qualification

With only frame indices, the script reports the signed correlation lag and leaves arrival-time difference unknown. A shared-reference timestamp for each **first sample** adds a constraint. Under the stated A reference rate and constant relative clock model, B's arrival time minus A's is the difference of frame-zero epochs plus the fitted lag intercept divided by 48 kHz. This includes differences between the two receive paths. The supplied [epoch record](synthetic_epochs.json) puts B's generated epoch 2 ms after A's. It gives an estimated difference of 2,209.44 µs, with 1.78 µs fit standard error and a separate 0.50 µs timestamp error bound. Both the epochs and their bounds are synthetic. The tool rejects host-arrival timestamp provenance, different reference domains and an incomplete continuous-frame count.

For physical qualification, split the same characterized source into the two receiver paths. Record cable delays, gain, RF settings, reference-clock configuration, phase resets, requested and read-back rates, continuity counters and first-sample timestamp provenance for each radio. Run common-reference and independent-clock cases. Preserve original I/Q and calibration evidence. Analyze only contiguous windows with the correct nominal rate, pilot frequency and lag range. A hardware timestamp needs an independently established mapping to the same domain and a stated error bound. With unknown timestamp offset or unknown continuity, the corresponding physical latency or drift claim remains unqualified. [Hardware evidence requirements](../HARDWARE_PROFILES.md).

The automated regression runs the saved graph, checks every exported PCM pair against the two input samples, and exercises all five cases plus timestamp rejection. Run it with an absolute path to the runtime executable. All bundled measurements are generated offline. Physical two-radio measurements are scheduled for [0.5.0](../../../docs/RELEASE_0.5.0.md#physical-rf-qualification).

The diagram, fixtures and verifier use GPL-3.0-or-later. This guide uses CC-BY-4.0. Original S7 work by Oleksiy Lukin and S7 contributors. The channel context comes from MIT 6.973 lectures 20–21 and MIT 6.450 chapter 9. The independent-clock experiment is an S7 extension. [Course source map](../SOURCES.md).
