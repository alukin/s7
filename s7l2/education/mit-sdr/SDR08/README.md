# SDR08 · AM envelope and coherent detection

Can a receiver lose the message even though the carrier and both sidebands are present? Compare two detectors on the same 16 ms recording, then introduce a phase error only in the coherent receiver.

1. Copy the lab directory to a writable location and launch Studio there. Open [the modulator](modulate.s7diagram) with the s7radio plugin available. Run once to write **generated.wav**. A 750 Hz cosine at 0.75 full scale drives a full-carrier AM modulator with depth 0.5. The complex frequency shifter places the carrier at +6 kHz. This graph writes 768 stereo PCM16 I/Q pairs to disk.
2. Open [the receiver](detect.s7diagram) and run with the supplied **carrier.wav**. Open **Detected envelopes**. The magnitude detector and aligned in-phase detector give the same envelope. Both rise from zero filter history over the first eight samples. The two traces overlap when aligned.
3. Select **Receiver oscillator**, press **F4**, and change **phase** from 0 to 1.0471975511965976 radians (60°). Save a copy, reopen and rerun. The coherent envelope is now half as large. At π/2 radians it falls to the quantization floor. The magnitude detector continues to recover the envelope. To repeat with your generated signal, change the **Recorded IF** file path to **generated.wav**.
4. Inspect the sidebands and output with the bundled verifier. Give it the path to s7runtime and, when needed, the directory containing the s7radio plugin. It runs both diagrams in a temporary directory.

```sh
python3 check_am.py /path/to/s7runtime --plugin-dir /path/to/s7/plugins
```

**Predict the three spectral lines.** In full-scale units the complex IF is z[n] = (2/3 + 0.25 cos(2πn/64)) exp(j2πn/8). Expanding the cosine gives a carrier of 2/3 FS at +6 kHz and sidebands of 1/8 FS at +5.25 and +6.75 kHz. The message never drives the envelope through zero.

**Predict the detectors.** The magnitude branch measures |z|. The coherent branch translates the carrier to DC and projects onto the real axis, scaling the entire envelope by cos(phase error). Both detectors retain the carrier's DC component. Their identical eight-tap moving averages have a group delay of 3.5 samples. At 48 kHz they pass the 750 Hz tone with gain sin(8π/64)/(8 sin(π/64)). The settled envelope's AC amplitude is therefore about 0.24373 FS. The verifier measures this component over eleven whole cycles after startup and checks every earlier output separately. [Verifier](check_am.py).

**Recording and provenance.** The original S7 fixture is the analytic IF above, independently rounded componentwise to signed PCM16 with scale 32768. Its SHA-256 is `7896ea5ecdd0486fd706987569b6efcbee40ce4dc4d33b6b08bd0a914d3efe11`. Sample indices provide the time base. Oleksiy Lukin and S7 contributors provide the diagrams, recording and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0. [I/Q recording](carrier.wav).

This original exercise illustrates modulation and demodulation in MIT 6.02, Fall 2012, chapter 14, and MIT 6.450, Fall 2006, chapter 6. Sources checked December 3, 2026. [6.02 chapter 14](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/resources/mit6_02f12_chap14/) and [6.450 chapter 6](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_6/).
