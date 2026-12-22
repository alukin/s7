# AU09 · Tremolo and vibrato

Open [the effects diagram](effects.s7diagram). Open **Gain and sample delay** and run the saved 0.25 s profile. The input WAV holds 12,000 mono PCM16 samples of a 1 kHz tone at 48 kHz and 8,192 codes peak. Listen to or inspect the channels separately. The left channel applies tremolo by changing gain. The right channel applies vibrato by moving a delay tap. Both branches share one oscillator.

1. Run at 4 Hz. The scope shows one modulation cycle. The left gain varies between 0.25 and 1, and the right delay between 48 and 144 samples. Predict where pitch will be lowest. A delay growing most rapidly makes the read position advance most slowly. At maximum delay, the delay has stopped growing and the instantaneous pitch returns to 1 kHz.
2. Select **Shared LFO**, press **F4**, change **frequency_hz** to 8, save a copy and reopen it. The scope now shows two cycles. The peak-to-peak gain and delay stay fixed. The tremolo sidebands move twice as far from the carrier, and vibrato's pitch deviation doubles.
3. Restore 4 Hz. Set **Tremolo half-depth** to zero to obtain unity gain. Independently set **Vibrato excursion** to zero to obtain a fixed 96-sample (2 ms) delay. Set the shared LFO phase to −π/2 with the original depths to start at minimum gain and delay. Both branches retain their relative phase.

## Independent checks

At sample n, let s = sin(2πrn/48000 + φ), where r is the modulation rate in hertz. The left gain is 1 + h(s−1) with h = 0.375. For a sine input of peak A, the carrier peak is A(1−h), and each first sideband has peak Ah/2. In the saved file these are 5,120 and 1,536 PCM codes. Each sideband’s complex coefficient also depends on the initial phase. A magnitude-only spectrum would miss a sign reversal.

The vibrato channel linearly interpolates the two recorded samples surrounding n−D, with D = 96 + Es samples and E = 48. The history starts at zero. The ideal tone's instantaneous frequency is 1000 × [1 − (2πrE/48000) cos(2πrn/48000 + φ)] Hz. Linear interpolation and PCM rounding introduce small waveform errors. The verifier independently measures pitch from adjacent rising zero crossings after startup.

| Profile | Tremolo sidebands | Measured vibrato range |
| --- | --- | --- |
| Saved, 4 Hz | 996 and 1,004 Hz, 1,536 codes each | 974.876–1,025.137 Hz |
| Edited, 8 Hz | 992 and 1,008 Hz, 1,536 codes each | 949.763–1,050.269 Hz |
| Shallow, 4 Hz, h = 0.125 and E = 16 | 996 and 1,004 Hz, 512 codes each | 991.639–1,008.380 Hz |

After running the 8 Hz edit, check the exported stereo WAV with the command below. The final argument is the oscillator rate. The command assumes the saved depths and zero initial phase.

```sh
python3 check_effects.py --check-output output.wav 8
```

The [verifier](check_effects.py) accepts an absolute runtime path to exercise all profiles. It checks every rendered sample, projects the tremolo channel onto the carrier and both sidebands, and measures the vibrato periods. The negative-phase and independent zero-depth controls distinguish the effects. A requested delay below zero faults the graph. The fake duplex test compares the saved, faster and negative-phase renders at three capture chunk sizes. The [verification matrix](../VERIFICATION_MATRIX.md) documents the recorded BOMGE tests and their timing limits.

This original S7 lab applies the fractional-delay and rate-conversion topics of MIT 6.341, Fall 2005, lectures 4–5. [MIT lecture notes](https://ocw.mit.edu/courses/6-341-discrete-time-signal-processing-fall-2005/pages/lecture-notes/). The guide uses CC-BY-4.0. The diagram, recording and verifier use GPL-3.0-or-later, Oleksiy Lukin and S7 contributors.
