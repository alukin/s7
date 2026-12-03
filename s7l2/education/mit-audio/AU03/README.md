# AU03 · Inspect and edit a tone equalizer in Studio

From the s7l2 directory, launch Studio with the fixture directory as its working directory.

```sh
(cd education/mit-audio/AU03 && ../../../build-release/s7studio/s7studio tone_eq.s7diagram)
```

1. Open the **Filtered output** scope and run the diagram with its saved settings. The two input impulses have opposite polarity and arrive 511 frames apart. Zoom in on the first impulse to inspect its decay. The scope reports amplitude in units of full scale, before PCM16 rounding.
2. Select **1.6 kHz · dB**, press **F4**, and change the value from **−9** to **+6**. Predict how the filter's response to the same input will change. Studio takes the gain values from the diagram at the start of each run. An edit made with a run paused takes effect on the next run.
3. Run again. Each run writes 1,024 stereo frames to `output.wav` in the working directory. Both channels carry the same signal. After rounding the first scope sample to PCM16, the first run gives 4,671 and the edited run gives 5,439. To convert the scope reading, multiply by 32,768 and round to the nearest integer.
