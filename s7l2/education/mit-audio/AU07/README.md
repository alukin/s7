# AU07 · Audio dynamics

## Noise gate release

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

## Peak compressor

Open [compressor.s7diagram](compressor.s7diagram) from the same working directory. It uses the same stepped tone and writes a fresh stereo `output.wav`. Open **Compressor response** to see the detected envelope in full-scale units, the linear gain and the signed output. Observe the first loud sample before zooming in on the settled level.

The envelope starts at zero. Each sample it moves 1/16 of the way toward a rising input magnitude or 1/64 of the way toward a falling one. The threshold is 0.125 full scale. Below threshold the gain is one. Above threshold the saved 4:1 ratio turns each 4 dB of excess envelope level into 1 dB of excess output level once the envelope settles. During attack or release the current input and the envelope can differ.

1. Run the saved settings. Frames 480 and 481 pass at full gain while the detector catches up with the loud onset. Gain reduction begins at frame 482. The last loud frame (959) has output magnitude 5,793 PCM16 codes.
2. Inspect frame 960. The input has already dropped to 2,048 codes, while the envelope still holds the gain down. The output magnitude is 732 codes. Unity gain returns at frame 1,083.
3. Select **Gain exponent**, press **F4**, change **exponent** from −0.75 to −0.5 and rerun. This changes the ratio from 4:1 to 2:1. The detector timing stays the same and the last loud frame now has magnitude 8,192. For a unity-gain control, set the exponent to zero.

For a ratio `R`, the gain exponent is `1/R − 1`. The graph raises the larger of one and the envelope divided by threshold to that power. This keeps gain at unity through silence and preserves the polarity of the audio.

## Sample-peak limiter

Open [limiter.s7diagram](limiter.s7diagram) from the AU07 directory. Open **Limiter response** and run the saved settings. The stepped tone reaches 0.5 full scale at frame 480. With the saved ceiling of 0.25, even that first loud sample has output magnitude 8,192 PCM16 codes.

1. Inspect the **envelope**, **gain**, and **output** traces together. The detector takes the larger of the current input magnitude and 0.99 times the previous peak. The gain is the ceiling divided by the larger of the ceiling and the detected peak. Use a positive ceiling at or below one full scale.
2. Follow the drop at frame 960. The retained peak decays exponentially, letting the quiet tone recover gradually. Gain reaches one at frame 1,028. The input peak ended at frame 959, so the first release multiplication occurs at frame 960.
3. Select **Peak ceiling**, press **F4**, change **value** from 0.25 to 0.125, and rerun. The loud section now peaks at 4,096 codes, and unity gain returns at frame 1,097. Check positive and negative half-cycles in the exported stereo WAV.

The ceiling applies to digital sample magnitudes. Reconstructed analog peaks between samples require a separate true-peak measurement.
