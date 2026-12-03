# SDR07 · Automatic gain control and ADC headroom

Predict what a receiver does on the **first sample** after its input amplitude jumps from 1/16 to 3/4 full scale. The gain applied to this sample was determined by the previous sample. A four-bit ADC clips until the gain loop catches up.

1. Copy this lab directory to a writable location, start Studio there and open [the gain-control diagram](gain_control.s7diagram). Open **Gain and detector** and run the saved 30 ms profile. The loop consists of the **Level error**, **Update gain**, **Gain limits** and one-sample **Applied gain** delay. Its output is a linear voltage ratio applied equally to I and Q. The detector reads the magnitude before quantization.
2. Inspect the gain and detector traces at sample 480. The input amplitude increases twelvefold. The detector briefly reads about 5.52 FS, and the exported ADC clips on 11 samples. During the subsequent silence the gain rises to its upper limit of 8. When the quiet tone returns at sample 1088, its first amplified magnitude is 0.5 FS.
3. Select **Target level**, press **F4** and change **value** from 0.46 to 0.32. Save a copy, reopen it and rerun. Extra headroom reduces overload to nine samples. The settled four-bit output has a lower signal-to-quantization-error ratio at this target. Check both the applied gain and both ADC outputs from the lab directory.

```sh
python3 check_agc.py --check-output . 0.32
```

### Gain, state and quantization

For input magnitude A and target T, the detector measures A·g[n]. The receiver applies g[n] and stages g[n+1] = clamp(g[n] + (T − A·g[n])/4, 0, 8). The initial gain is 1. While a nonzero amplitude is constant and the limits are inactive, gain k samples after a step is T/A + (g[0] − T/A)(1 − A/4)ᵏ, with g[0] taken at the start of that plateau. In silence gain increases by T/4 per sample until the upper limit. A gain of 2 means the output amplitude is twice the input amplitude, or +6.02 dB relative to unity. These controls have no calibrated relationship to an RF device's gain setting.

The ADC rounds each component to the nearest multiple of 1/8 FS, with ties toward the positive level, then clamps to codes −8 through +7. **output.wav** stores the two ADC codes multiplied by 4096. **gain.wav** stores each applied gain multiplied by 2048 and rounded to a signed PCM16 code. A rail value can also result from ordinary rounding. The verifier counts overload only when the unbounded rounded code falls outside −8 through +7.

The independent check compares all 1,440 gain samples and I/Q pairs with the closed-form response. It also freezes gain and probes both sides of every ADC threshold. SQNR uses the ratio of summed squared pre-ADC magnitudes to summed squared complex quantization errors on indices 800–959. This measures deterministic error for this particular carrier. [Verifier](check_agc.py).

### Recording and source

The original S7 stereo PCM16 fixture rotates by a quarter turn per sample at 48 kHz, starting on positive I. The amplitudes in PCM codes are 2,048 for indices 0–479, 24,576 for 480–959, zero for 960–1087, and 2,048 for 1088–1439. Sample indices supply the time base. The SHA-256 of [levels.wav](levels.wav) is `fd7d6b2125c7e03815cab3f377d5658c103382d470bba9222c8759911289ce6d`. Oleksiy Lukin and S7 contributors provide the diagram, recording and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0.

This original S7 lab illustrates quantization and noise topics from MIT 6.450, Fall 2006, chapters 3 and 7, checked December 3, 2026. [Quantization](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_3/) and [Random processes and noise](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_7/).
