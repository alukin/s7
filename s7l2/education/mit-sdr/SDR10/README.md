# SDR10 · OOK/ASK frame detection

Find the first payload symbol from a known preamble, then watch the receiver lose frames when its threshold drifts. The transmitter and receiver share carrier phase and symbol timing in this exercise. Only the frame position is unknown to the detector.

1. Copy this directory to a writable location and launch Studio there. Run [the modulator](modulate.s7diagram). **symbols.wav** contains four frames of binary codes at 12,000 symbols/s. A zero-order hold produces four samples per bit and a complex oscillator places the carrier at +12 kHz. The two OOK amplitudes are zero and 0.125 FS. The modulator writes **generated.wav** at 48 kHz.
2. Open [the receiver](detect.s7diagram), run the 16 ms profile and open **Sample, threshold and frame marker**. The receiver coherently downconverts the supplied I/Q, averages four in-phase samples and compares the result with a threshold of 0.062502 FS. The threshold lies just above the midpoint to give a deterministic decision at a quantized tie. Inspect sample indices 83, 275, 467 and 659. Each marker identifies the **last sample of the preamble**. The next symbol starts the payload.
3. Select **Threshold drift (FS/s)**, press **F4** and set **value** to 8. Save a copy, reopen it and rerun. The ramp passes the on level just before the midpoint of the recording. Only the first two markers survive, and 48 of the 192 symbol decisions change.
4. For two-level ASK, set the modulator's **Off amplitude** to 0.09375 FS. The on amplitude becomes 0.21875 FS. Run the modulator again and point **Recorded OOK** at **generated.wav**. Restore zero threshold drift. With the original threshold, both levels decode as ones. Set the **Decision threshold** initial value to 0.156252 FS and all four markers return.

### Decisions and frame timing

The 48-symbol frame has eight leading zero bits, the 13-bit Barker preamble **1111100110101** and 27 payload bits **001101011001010101101001101**. Bits are sent left to right. The receiver decides at sample 4k+3 for symbol k. A causal FIR gives each expected preamble one a weight of +1 and each zero a weight of −1, with four samples between taps. Only an exact match attains score 9. A symbol-end pulse qualifies the marker. **output.wav** stores decision and marker as integer codes 0 or 1 on the two respective channels. [Input symbols](symbols.wav) and [I/Q recording](carrier.wav).

### Measure bit errors in noise

Run the verifier to compare the exported decisions with an independent receiver and then measure BER for random equiprobable bits. At each of 0, 4 and 8 dB it runs eight independently seeded 2,048-bit trials. Each I/Q component receives zero-mean Gaussian noise before PCM16 rounding. For L = 4 samples per symbol, on amplitude A and per-component noise variance σ², the average bit energy to noise density ratio is Eb/N0 = LA²/(4σ²). The ideal midpoint receiver has BER = 0.5 erfc(√(Eb/N0)/√2). The verifier reports a two-sided 99.9% Wilson interval at each SNR and compares all individual production decisions with the reference. [Verifier](check_ook.py).

```sh
python3 check_ook.py /path/to/s7runtime
```

**Provenance.** The original S7 fixtures use sample indices for timing. The SHA-256 of symbols.wav is `7ef3da4fa26f19cf288d8f4193028e4eae2b2e4d47018afd3b944145c2537481`, and that of carrier.wav is `d733d066a40f59fd8d182d09d1356dc114a94c2b0955826b10cb8dfe1461f348`. Oleksiy Lukin and S7 contributors provide the diagrams, fixtures and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0.

This original exercise illustrates binary signaling and modulation from MIT 6.02, Fall 2012, chapters 4 and 14, checked December 3, 2026. [Digital signaling](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/resources/mit6_02f12_chap04/) and [Modulation and demodulation](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/resources/mit6_02f12_chap14/).
