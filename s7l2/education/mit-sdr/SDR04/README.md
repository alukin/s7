# SDR04 · Receiver gain imbalance, DC and clipping

Launch Studio from this directory, open [the receiver diagram](receiver.s7diagram), then open **Receiver spectrum** and run. The input is a 6 kHz complex tone sampled at 48 kHz with small, repeatable noise on each component. The model doubles I, adds a 1/32 full-scale offset to I, and quantizes both channels to signed PCM16. The viewer measures the samples after quantization.

1. Locate the carrier at +6 kHz, the image at −6 kHz and the DC spike at 0 Hz. For an input tone of amplitude A and an I gain of g, expanding the sine and cosine into complex exponentials gives carrier amplitude A(g+1)/2 and image amplitude A(g−1)/2. At gain 2 the image should lie 9.54 dB below the carrier.
2. Select **I gain**, press **F4**, change **factor** to 8 and rerun. The I converter saturates. Image rejection falls to 3.65 dB and 768 of the 1,024 I samples reach a rail. Save a copy and reopen it to repeat the measurement.
3. Inspect the exported stereo file with the reference command below. It checks each I/Q pair against the input codes and measures the residual power after removing the fitted DC, carrier and image. The gain-2 residual is −63.80 dB relative to one full-scale squared, integrated across the entire sampled bandwidth. At gain 8 the residual also contains clipping distortion.

```sh
python3 check_receiver.py --check-output output.wav 8
```

The original S7 fixture uses 1,024 complex samples at indices 0–1023. Each component is rounded to the nearest integer PCM code at tone amplitude 8,192, then receives independent uniform integer noise from −16 to +16 (Python Random seed 704, I before Q). The SHA-256 of [receiver.wav](receiver.wav) is `993ffc22f9f25bb66656f69e3c7f6e02aba6963d3718af7115494b3b103e2dc8`. Sample indices supply the time base. Live radio settings and clock readback require a separate RX run.

The original receiver model illustrates quantization and noise from chapters 3 and 7 of MIT 6.450, Fall 2006, checked December 3, 2026. [Quantization](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_3/) and [Random processes and noise](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_7/).

Oleksiy Lukin and S7 contributors provide the diagram, fixture and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0.
