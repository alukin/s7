# AU08 · Chorus and flanger

Open [the effects diagram](effects.s7diagram) from a writable copy of this directory and run its 0.25 s profile at 48 kHz. The mono input combines 440 Hz and 1,200 Hz tones with seeded low-level noise. The stereo output puts chorus on the left and flanger on the right. Both channels mix equal parts dry and wet signal.

1. Open **Delay sweep**. The chorus oscillator starts at 720 samples (15 ms) and rises to 900 samples. Its 2 Hz modulation completes half a cycle in this record. The flanger runs at 4 Hz and completes a full cycle between 24 and 72 samples (0.5–1.5 ms). A moving tap changes the timing of the wet copy. Adding that copy to the input also produces frequency-dependent reinforcement and cancellation.
2. Set **Flanger delay (samples)** amplitude to 0, save a copy, reopen it and rerun. The flanger trace stays at 48 samples. The chorus continues sweeping. Compare the exported file with the independent calculation below.
3. Restore amplitude 24 and set **Flanger polarity** factor to −1. This flips the wet branch at the final mixer while preserving the feedback sign. The verifier covers this variation and frozen-delay tone experiments.

```sh
python3 check_effects.py --check-output output.wav 0
```

## Reading a fractional tap

For delay D = k + f samples, where k is the integer part and 0 ≤ f < 1, the tap reads (1−f)x[n−k] + f x[n−k−1]. Both sample histories start at zero. Before file output the left channel is half the current input plus half the chorus tap. For the flanger, the tapped signal is the current input plus 0.4 times the **previous** wet sample. **Feedback memory** supplies that one-sample causal delay explicitly. The final right channel combines the current input with the signed wet tap. Each diagram step advances both oscillators and both histories once.

The **Fractional Delay** element accepts finite F64 control values from zero through its configured maximum in local samples. It allocates delay storage at construction. At zero delay the current input passes through. An out-of-range control faults the run. A sudden change inside the allowed range is valid and can create a discontinuity.

## Measurements

The [verifier](check_effects.py) computes each read position from the absolute sample index and linearly interpolates the input history. It evaluates both output channels over all 12,000 samples and allows the final PCM16 rounding.

- **Interpolation**. With feedback off, a delay of 24.25 samples splits a single wet impulse across samples 24 and 25 in a 3:1 ratio. The right-channel PCM codes are 3,072 and 1,024.
- **Comb notches**. With positive wet polarity, equal dry/wet levels and zero feedback, a fixed integer delay D has its first null at 48,000/(2D) Hz. At 24 samples, a 1 kHz input cancels after startup while a 333⅓ Hz tone survives. At 72 samples, the 333⅓ Hz tone cancels. These frozen profiles isolate the notch frequencies over the range of the sweep.
- **Control discontinuity**. On the 333⅓ Hz tone, switching the delay from 24 to 72 at sample 6,000 produces a step of approximately 3,200 PCM codes. This contrasts with the bounded increments of the sine modulation in the saved profile.

Run the verifier with the absolute path to the runtime executable to repeat the file experiments. The fake duplex regression compares the saved and polarity-inverted renders with the same DSP graph paced by simulated capture and playback. Physical audio behavior, timing margins and release-candidate qualification remain open.

This original S7 experiment uses fractional delay and phase topics from MIT 6.341, Fall 2005, lectures 2–4. [MIT lecture notes](https://ocw.mit.edu/courses/6-341-discrete-time-signal-processing-fall-2005/pages/lecture-notes/). The guide uses CC-BY-4.0. The diagram, recording and verifier use GPL-3.0-or-later, Oleksiy Lukin and S7 contributors.
