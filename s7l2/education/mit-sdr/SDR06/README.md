# SDR06 · Select a channel before decimation

A 48 kHz I/Q recording contains two channels, at +7.5 and +18 kHz. The saved graph tunes one channel, low-pass filters the mixed signal and retains one complex output for every four input samples. The second channel is strong enough to make a missing anti-alias filter easy to detect.

1. Copy this lab directory to a writable location, start Studio there and open [the channel-selection diagram](decimate.s7diagram). Open **Selected channel** and run the 64 ms profile. **Channel tuning** shifts the input by −6 kHz. The wanted tone appears at +1.5 kHz at about −18.06 dBFS. The other tone moves to +12 kHz, where unfiltered decimation would fold it onto DC.
2. Select **Channel tuning**, press **F4** and change **shift_hz** to −16500. Save a copy, reopen and run. The stronger channel now appears at +1.5 kHz at about −12.04 dBFS. The unwanted tone falls at −9 kHz before decimation and would alias to +3 kHz.
3. Run the following command in the lab directory after the second run. Compare the unwanted tone measured in the exported recording with the same tone in an unfiltered every-fourth-sample reference. Use −6000 as the final argument to check the first run.

```sh
python3 check_decimation.py --check-output output.wav -16500
```

**Filter and timing.** The resampler uses a symmetric 147-tap low-pass FIR with a Kaiser window, 4.8 kHz passband edge, 6 kHz stopband edge and 60 dB design attenuation. Its group delay is 73 input samples, about 1.521 ms. At startup it extends the first sample backward. Output m uses input samples through index 4m. Input sample zero and output sample zero have the same model time. The WAV source runs at 48 kHz, while the output file and Studio snapshot clock both run at 12 kHz. This gives one observed sample per output period. The last of the 768 outputs uses input index 3068.

**Independent check.** The verifier evaluates the ideal sinc and Kaiser window independently, convolves the recorded I/Q after frequency translation, then compares all 768 quantized complex outputs. It also splits the taps into four branches by their index modulo four and checks that their sum reproduces the direct convolution. Projection of the final 512 samples measures the wanted and aliased tones after startup. [Verifier](check_decimation.py).

**Fixture.** The original S7 stereo PCM16 recording contains 3,072 samples. At index n its ideal complex code is 4096 exp(j2π·7500n/48000) + j8192 exp(j2π·18000n/48000), rounded separately for I and Q. Sample indices provide the time base. The SHA-256 of [channels.wav](channels.wav) is `78a5f67795d82fcb0d7019d334a5a05f4f137d5b69da816d7d9cc0fda6982506`. Oleksiy Lukin and S7 contributors provide the recording, diagram and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0.

This original S7 exercise illustrates convolution and frequency response from MIT 6.02, Fall 2012, chapters 11–12, and the FIR design topic of MIT 6.S965, Fall 2025, Week 3. Sources checked December 3, 2026. [6.02 readings](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/pages/readings/) and [FIR Design and Deployment](https://rfsoc.mit.edu/6S965/F25/assignments/week03).
