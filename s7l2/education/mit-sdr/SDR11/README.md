# SDR11 · Continuous-phase binary FSK

Compare two tone spacings over an eight-sample symbol. The receiver measures the magnitude of a complex correlation with each candidate tone, so a symbol can arrive with any starting phase. The transmitter switches the frequency of a single oscillator and carries its phase into the next symbol.

1. Copy this lab directory to a writable location and start Studio there. Run [the modulator](modulate.s7diagram) for the saved 16 ms. It holds each 6 ksymbol/s input bit for eight samples at 48 kHz. Zero selects −1.5 kHz and one selects +4.5 kHz. Both have amplitude 0.125 FS. The output **generated.wav** contains 96 symbols.
2. Open [the receiver](detect.s7diagram), run and open **FSK correlations**. Inspect the two traces at indices 8k+7, the last sample of each symbol. The active branch reads about 0.125 FS and the other reads nearly zero. The 6 kHz spacing is one complete difference-frequency cycle over eight samples, so the complex tones are orthogonal. **output.wav** holds the space and mark magnitudes, and **bits.wav** stores decision codes 0 and 1. Use symbol-end samples for decisions.
3. Set the receiver **Mark mixer** shift to −1500 Hz, save a copy, reopen and rerun the original recording. The mistuned mark branch now receives energy from both tones. To test a matched, nonorthogonal pair, also change the modulator **Mark frequency** to +1500 Hz, rerun it and point the receiver's **Recorded FSK** file path to **generated.wav**. Both branches now match their own tones, but the half-cycle of separation leaves about 64.1% amplitude in the other branch even without noise.

**Phase check.** The oscillator emits at its current phase before advancing by 2πf/48000 for the next sample. In the saved profile each symbol advances phase by −π/2 or 3π/2. A transmitter that restarted its oscillator on each symbol would disagree with the fixture at the first symbol boundary. The verifier compares all I/Q codes with accumulated phase for both spacings.

**Receiver check.** For a block of eight samples, multiply each sample by the conjugate unit phasor at each candidate frequency, sum, and divide the magnitude by eight. The bit is one if the mark magnitude is larger. The verifier checks both magnitudes and the decision at each symbol end. An offset Δf produces a normalized correlation magnitude |sin(8πΔf/48000)/(8 sin(πΔf/48000))|, with value one at zero offset. The model assumes known symbol timing.

**Noise check.** For orthogonal, equal-energy binary FSK in complex white Gaussian noise, the noncoherent bit-error probability is 0.5 exp(−Eb/(2N0)). Here Eb = 8A² and N0 = 2σ², where σ is the standard deviation of each noise component. Eight independently seeded 2,048-symbol trials per SNR compare the production decoder to this probability. [Verifier](check_fsk.py).

```sh
python3 check_fsk.py /path/to/s7runtime
```

The original S7 fixtures repeat the bit word 0110100111000101 six times, in the written order, with initial carrier phase zero. Sample indices supply the time base. The [symbols](symbols.wav) have SHA-256 `11cb718038bc700966574ea81d2acbe0a22b02c2ac22ad97673ecc10d981ed9c` and the [I/Q recording](carrier.wav) has SHA-256 `1fd62dd4a7a4a04ef4b39a23a99afc7081eea65a865283088c8e1752d354e003`. Oleksiy Lukin and S7 contributors provide the diagrams, fixtures and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0.

This original S7 exercise draws on modulation in MIT 6.02, Fall 2012, chapter 14 and MIT 6.450, Fall 2006, chapter 6. Sources checked December 3, 2026. [Modulation and Demodulation](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/resources/mit6_02f12_chap14/) and [Channels, modulation, and demodulation](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_6/).
