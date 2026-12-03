# SDR09 · Frequency from consecutive I/Q samples

An FM receiver can estimate signed instantaneous frequency from two consecutive I/Q samples. In this exercise the carrier phase crosses the −π to +π boundary 96 times. Inspect the phase increment before changing the receiver calibration.

1. Copy this lab directory to a writable location, start Studio there with the s7radio plugin and open [the modulator](modulate.s7diagram). Run the 16 ms profile. It writes **generated.wav**, a 48 kHz stereo PCM16 recording with I first and Q second. The 750 Hz message has amplitude 0.75 and mean 0.125. At 12 kHz deviation per unit message this gives frequencies from −7.5 to +10.5 kHz.
2. Open [the receiver](detect.s7diagram), run the saved profile and open **FM phase and message**. Inspect the raw phase increment (rad/sample) and the filtered, normalized message (dimensionless). Both start at zero because the discriminator needs a preceding sample. After startup the message filter delays the recovered tone by one sample and slightly attenuates it.
3. Select **Receiver deviation**, press **F4** and change **deviation_hz** from 12000 to 18000. Save a copy, reopen and run again. The raw phase increments stay the same. The filtered message amplitude falls from about 0.7482 to 0.4988 because the receiver divides the measured frequency by a larger deviation. To replay the generated file instead of the supplied analytic recording, edit **FM recording** and set **file_path** to **generated.wav**.

### Check the phase and deviation

At index n the message is m[n] = 0.125 + 0.75 cos(2πn/64). The modulator adds 2π·12000·m[n]/48000 to its phase before emitting each sample. The receiver measures the principal angle of z[n] times the conjugate of z[n−1]. For example, a transition from +179° to −179° represents a +2° advance. Subtracting those two wrapped angles directly would give −358°.

Multiplying the increment by 48000/(2π) gives frequency in Hz. The receiver divides by the configured deviation and applies the causal FIR with taps [1/4, 1/2, 1/4]. At 750 Hz its gain is cos²(π/64). **output.wav** stores the phase increment divided by π in the first channel and the filtered message in the second, both scaled to signed PCM16.

The verifier predicts the complex phasor with a finite cosine sum, independently unwraps the recorded angles and compares all 768 output pairs, including startup. Its negative case drives the modulator beyond half a turn per sample and checks that the run fails without publishing the file. [Verifier](check_fm.py).

```sh
python3 check_fm.py /path/to/s7runtime --plugin-dir /path/to/s7/plugins
```

**Fixture and provenance.** The original S7 recording uses the message and phase law above with initial phase zero, complex amplitude 24,576 PCM codes and componentwise rounding. The sample indices supply the time base. Its SHA-256 is `57ae36dd833ae376fc848c61e4948da9ee716bf12cc72db7f8dfd9b4a066bf76`. Oleksiy Lukin and S7 contributors provide the diagrams, verifier and fixture under GPL-3.0-or-later and this guide under CC-BY-4.0. [I/Q recording](carrier.wav).

This original S7 exercise draws on the modulation topic of MIT 6.02, Fall 2012, chapter 14. MIT 6.S965, Fall 2025, Week 7 provides the broader RFSoC laboratory context. Sources checked December 3, 2026. [Modulation and Demodulation](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/resources/mit6_02f12_chap14/) and [Week 7 RFSoC laboratory](https://rfsoc.mit.edu/6S965/F25/assignments/week07).
