# AU05 · Reverberation with parallel combs and an all-pass diffuser

Open [the reverb diagram](reverb.s7diagram) from a writable copy of this folder, open **Diffusion and decay**, and run the saved 0.2 s profile. The input is a mono impulse of 0.5 full scale at frame zero followed by silence at 48 kHz. The stereo **output.wav** mixes 25% dry signal with 75% wet signal in each channel. The right wet path carries the average of two feedback combs. The left wet path passes that average through a diffuser.

1. Predict the first two wet arrivals. Comb A delays its input by 149 samples, comb B by 211. Each contributes half its output. The first wet arrival on the right is +0.25 FS at frame 149. The left diffuser produces −0.125 FS at that frame and +0.1875 FS at frame 202. Inspect the two wet traces, then compare with the exported PCM values below.
2. Select **Feedback A**, press **F4**, and change **factor** from 0.75 to 0.25. Save a copy, reopen it, and rerun. The first arrival stays fixed. Compare right-channel frames 149 and 298 to measure the effect of one trip around comb A.
3. Inspect the late tail. The diffuser redistributes energy among delayed arrivals. Compare the summed squares of the two exported channels from frame 1 onward. Frame 0 carries only the common dry impulse.

| Zero-based frame | Saved left PCM | Saved right PCM | Contribution |
| --- | ---: | ---: | --- |
| 0 | 4096 | 4096 | Dry impulse |
| 149 | −3072 | 6144 | First arrival from comb A |
| 202 | 4608 | 0 | First delayed all-pass tap |
| 211 | −3072 | 6144 | First arrival from comb B |
| 298 | −2304 | 4608 | First feedback return from comb A |

A comb with delay D and feedback g contributes an impulse train at D, 2D, 3D, … with amplitudes 1, g, g², …. Its amplitude falls by 60 dB after −3D/(48000 log₁₀|g|) seconds when 0 < |g| < 1. Comb A gives 74.54 ms in the saved profile and 15.47 ms after the edit. These are decay times for one comb. The mixed stereo tail also contains comb B and the diffuser.

For comb mixture c, diffuser delay M = 53 and coefficient h = 0.5, the graph computes v[n] = c[n] + h v[n−M] and y[n] = v[n−M] − h v[n]. The diffuser's direct tap is −h. Its tap at kM is (1−h²)hᵏ⁻¹ for k ≥ 1. The infinite impulse response has unit magnitude response. The finite PCM recording has quantization error and omits the remaining tail.

The [verifier](check_reverb.py) constructs the impulse trains independently and checks both channels to within the final PCM rounding. It tests the saved and edited decay, signed overlapping impulses with negative feedback, and a nonzero delay history that produces output during silent input. A bounded file-only run with feedback 1.125 reaches 289 clipped channel samples. All stable profiles in the regression stay below the PCM rails.

```sh
python3 check_reverb.py /absolute/path/to/s7runtime
```

The CTest case **s7audio_reverb_duplex** replaces the file boundaries with a same-clock fake stereo capture/playback device. It sends the saved impulse and the signed test through the same DSP elements with capture chunks of 1, 7 and 31 frames and partial writes of up to 2 frames. It compares all drained samples with the headless WAV output. Physical audio latency, audible behavior and real-device deadline margins require separate measurements.

This original S7 experiment illustrates the all-pass and IIR structures in MIT 6.341, Fall 2005, lectures 3 and 7–8. [MIT lecture notes](https://ocw.mit.edu/courses/6-341-discrete-time-signal-processing-fall-2005/pages/lecture-notes/). The guide uses CC-BY-4.0. The diagram, impulse and verifier use GPL-3.0-or-later, Oleksiy Lukin and S7 contributors.
