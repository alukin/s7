# AU07 · Noise gate release

The input is a generated 1 kHz square tone at 48 kHz. Its magnitude starts at 0.0625 full scale, steps to 0.5 at frame 480, and returns to 0.0625 at frame 960. Keeping the quiet tone audible at the input makes the closing frame visible in the output.

The detector takes the greater of the current input magnitude and the previous envelope multiplied by the release factor. Its initial envelope is zero. The gate opens when the envelope reaches 0.25 and closes when it falls to 0.125. Between thresholds it retains its previous gain, either zero or one. The output is the signed input multiplied by that gain.

From the s7l2 directory, launch Studio with the fixture beside the diagram.

```sh
(cd education/mit-audio/AU07 && ../../../build-release/s7studio/s7studio noise_gate.s7diagram)
```

1. Open **Gate response** and run with the saved settings. Compare the envelope, gain and gated output at frame 480. Attack is instantaneous, so the first loud sample passes on both WAV channels.
2. Predict when the quiet tone will disappear. At frame 959 the envelope is 0.5. After the level drops it takes the envelope `ceil(log(0.125 / 0.5) / log(factor))` decay steps to close the gate. The first decay step is frame 960.
3. Select **Release multiplier**, press **F4**, change **factor** from 0.99 to 0.995 and rerun. Compare the gain transition with the prediction below. Studio timestamps WAV frame `n` at `(n + 1) / 48000` seconds. Each run writes both channels to `output.wav` in the working directory.

| Release multiplier | First open frame | First closed frame after the drop | Quiet frames passed |
| ---: | ---: | ---: | ---: |
| 0.99 | 480 | 1097 | 137 |
| 0.995 | 480 | 1236 | 276 |

Frame numbers start at zero. The slower release passes 139 additional quiet frames, about 2.90 ms. To explore a failure, set the multiplier to 1. Predict the final gain before rerunning, then inspect the retained peak and the quiet output.
