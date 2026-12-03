# SDR01 · Which way does a baseband tone rotate?

A synthetic 6 kHz phasor is stored as a stereo PCM16 WAV at 48 kHz. Channel 0 is I and channel 1 is Q. Frame zero starts at (8192, 0). Each subsequent sample advances the input phase by π/4. The [saved diagram](iq_rotation.s7diagram) combines I and Q and advances the phase by another π/8 per sample.

From s7l2, open the lab with its fixture in the working directory.

```sh
(cd education/mit-sdr/SDR01 && ../../../build-release/s7studio/s7studio iq_rotation.s7diagram)
```

1. Open **Signed baseband spectrum** and run. Predict the signed peak by adding the two rotation rates. The 512-bin display should show +9,000 Hz at approximately −12.04 dBFS. The bin spacing is 93.75 Hz.
2. Select **Q polarity**, press **F4**, set **factor** to −1, and rerun. Conjugation reverses the input rotation before the 3 kHz shift. Locate the new peak at −3,000 Hz and compare its level with the first run.
3. Inspect `output.wav` as paired I/Q samples. Across all 768 frames the prediction is the quantized input phasor multiplied by the complex exponential for the frequency shift, then rounded to the nearest PCM16 code per component.

The input is original synthetic S7 data, with no gaps or acquisition timestamps. The WAV SHA-256 is `95fa822fc8e0a33b6240ce7bcf1be96e8ea27e47a94ed575dc00ef6bb4d246a3`. The fixture phase convention is positive counterclockwise rotation in I+jQ. The experiment illustrates Fourier analysis in MIT 6.02 chapter 13 and signal representations in MIT 6.450 chapters 4–5. [Course sources](../SOURCES.md)
