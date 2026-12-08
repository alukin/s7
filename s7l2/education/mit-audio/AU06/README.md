# AU06 · Guitar overdrive: hard and soft clipping

Open [the overdrive diagram](overdrive.s7diagram). Open **Waveforms** and run the saved 0.25 s profile at 48 kHz. To compare the shapes, set the scope's time range to the first 2 ms, about three cycles. The **Spectrum** tab shows the harmonics, and the verifier below gives their exact levels. The input WAV holds 12,000 mono PCM16 samples of a 1,320 Hz tone at 16,384 codes peak (half of full scale), close to the highest note on a guitar. **Drive** multiplies the tone and **Bias** adds an offset. The left channel then clips hard at ±1, and the right channel follows tanh, a soft clip. Both have the same slope for small signals and the same ±1 ceiling. **Output level** scales both channels by 0.5 before conversion to PCM.

Time estimate: 45 minutes. Prerequisites: AU01 (PCM scaling), the DFT, aliasing and Fourier series. Offline only: no sound card is needed.

## Predict, then run

1. With drive 4, the peak of the driven tone is 2, so the hard clip flattens every half cycle above ±1. The soft clip rounds the same peaks to tanh 2 = 0.964. Both waveforms are odd functions of the input, so predict odd harmonics only: 3,960 Hz, 6,600 Hz and so on. The hard clip has a corner where clipping starts, so its harmonics fall off only as 1/k². The tanh curve has no corners, so its harmonics fall off much faster.
2. Select **Drive**, press **F4** and set **factor** to 1. The peak is 0.5, so the hard clip never clips. Its output is half of each input code, with ties rounded to the even code. The soft clip still bends the waveform slightly: its third harmonic is 34 dB below the fundamental.
3. Set the drive to 16. The tanh curve now spends most of each cycle near ±1, and its spectrum approaches the hard clip's.
4. Restore drive 4 and set **Bias** to 0.25. The clipping is no longer symmetric, so even harmonics appear (2,640 Hz) along with a DC offset. A pedal removes the DC with a coupling capacitor.

| Profile | Hard clip, left | Soft clip, right |
| --- | --- | --- |
| Saved, drive 4 | Fundamental 0.609 FS. H3 −12.9 dB, H5 −26.9 dB. Aliases −43.5 dB in total. | Fundamental 0.559 FS. H3 −15.5 dB, H5 −28.3 dB. Aliases below the PCM noise floor. |
| Drive 1 | Fundamental 0.250 FS. No harmonics: half of each input code. | Fundamental 0.236 FS. H3 −34.1 dB, H5 −66.6 dB. |
| Drive 16 | H3 −9.7 dB, H5 −14.5 dB. Aliases −32.0 dB. | H3 −10.0 dB, H5 −15.3 dB. Aliases −37.8 dB. |
| Drive 4, bias 0.25 | H2 −18.9 dB, H3 −13.6 dB. DC +0.042 FS. | H2 −20.9 dB, H3 −16.0 dB. DC +0.045 FS. |

Harmonic levels are relative to the fundamental. "Aliases" is the power in every bin that is not DC or a harmonic, relative to the fundamental's power.

## Aliasing: where the missing harmonics go

The clipped tone has harmonics at every odd multiple of 1,320 Hz, far beyond the 24 kHz Nyquist frequency. A 48 kHz signal cannot hold them, so each one folds back to its distance from the nearest multiple of 48 kHz. The 37th harmonic, at 48,840 Hz, lands at 840 Hz: below the fundamental and not a harmonic of it. That is what makes digital clipping sound harsh. Because 1,320 Hz and 48 kHz share only a 120 Hz grid, folded components land between the harmonics. Below harmonic 400 none of them falls on a harmonic. In the saved profile the 840 Hz alias is 64.0 dB below the fundamental on the hard-clip channel, and invisible on the soft-clip channel. At drive 16 it rises to −44.5 dB on the hard clip.

A better cure is to clip at a higher rate, for example 192 kHz, then filter down to 48 kHz. The harmonics between 24 and 96 kHz are then removed before they can fold. S7 0.3.0 cannot build that yet: it refuses a graph whose signal goes from 48 kHz to 192 kHz and back, because it treats the round trip as a loop between rate domains.

## Independent checks

Let x[n] be input code n divided by 32,768. Each channel computes y = 0.5·f(4x + b), with f the clip or tanh, and then rounds y × 32,768 to the nearest code, ties to even, within −32,768 to 32,767. The [verifier](check_overdrive.py) recomputes that for every sample of both channels. The tanh channel may differ from the formula only by the final rounding. The hard-clip arithmetic is exact in double precision, so its codes match the formula exactly.

The spectral checks use the continuous waveform, not the render. For a hard clip of g·sin θ with g > 1, the clipping angle is θc = asin(1/g), and harmonic k has the closed-form amplitude (4/π)[g·I_k + cos(kθc)/k], where I_k = ½[sin((k−1)θc)/(k−1) − sin((k+1)θc)/(k+1)] for k > 1 and I_1 = ½[θc − ½ sin 2θc]. For tanh and for bias, the verifier integrates one period of the continuous waveform with 32,768 points. It then folds every harmonic to its 48 kHz bin and compares each measured harmonic within 2×10⁻⁵ of full scale. The total alias power matches the folded prediction within 0.1 dB wherever it is above the PCM noise floor, around −85 to −95 dB.

After running the drive 16 edit, check the exported WAV with the command below. The arguments are the drive, then optionally the bias and the output level.

```sh
python3 check_overdrive.py --check-output output.wav 16
```

## Failure experiment: too much level

Set **Output level** to 1.5. The output converter then saturates at full scale, so it becomes a third, hard clipper after the soft one. In the 0.25 s render, 18,240 channel samples sit at the PCM limits. The soft-clip channel's third harmonic rises from −15.5 to −11.3 dB, and its aliases from the noise floor to −43.9 dB. On a live chain the same mistake would also be loud. Set **overflow** on both **Float to PCM** elements to `fault`, and the run stops with "value out of range" instead of clipping silently.

## Extension

Replace the tanh soft clip with the cubic x − x³/3, clamped beyond |x| = 1 and scaled to reach ±1. A cubic adds only a third harmonic until it clamps. Predict the drive where its aliases first appear, then check your prediction against the folded spectrum. Alternatively, add a first-order DC-blocking `IirFilter` after the biased clip and measure what it removes.

## Limitations

- The tone is synthetic. A real guitar has many partials, and they also intermodulate in the clipper. The verifier runs three seeded multi-tone inputs to confirm that the diagram follows the formula for any input. For those inputs the harmonic tables do not apply.
- The levels assume 48 kHz, so changing the run rate moves every alias.
- The live profile is not qualified yet: it needs a Hi-Z instrument input and bounded output level on a named sound card. The fake duplex test runs the same graph through the device path at three capture chunk sizes.
- 4× oversampling awaits rate-domain round trips in S7, as explained above.

This original S7 lab applies the quantization and multirate topics of MIT 6.341, Fall 2005, lectures 6 and 10–11. It is an S7-original effect, not an MIT assignment. [MIT lecture notes](https://ocw.mit.edu/courses/6-341-discrete-time-signal-processing-fall-2005/pages/lecture-notes/), checked 2026-12-08. The guide uses CC-BY-4.0. The diagram, recording and verifier use GPL-3.0-or-later, Oleksiy Lukin and S7 contributors.
