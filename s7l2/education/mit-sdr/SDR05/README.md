# SDR05 · Complex downconversion

What remains of a carrier when the local oscillator exactly cancels its frequency? In this exercise the answer is a **complex constant**. Its angle preserves the carrier's initial phase. A second tone lets you see what happens to the spacing between channels.

1. Copy this lab directory to a writable location and start Studio there. Open [the heterodyne diagram](heterodyne.s7diagram). Follow the two inputs to **Complex mixer**. One carries the recording. The other carries a unit phasor from **Local oscillator**, which starts at phase zero and advances by −3π/8 radians per sample.
2. Open **Signed baseband spectrum** and run the saved 16 ms profile. The +9 kHz carrier moves to DC. Its complex amplitude is approximately 6,144 + j4,096 PCM codes. The +10.5 kHz sideband moves to +1.5 kHz and retains its amplitude of j2,048 codes. The plotted magnitudes are about −12.94 and −24.08 dBFS respectively. Recover the complex amplitudes from the exported stereo file with the command below.
3. Select **Local oscillator**, press **F4**, and set **shift_hz** to +9000. Save a copy, reopen it and run again. The carrier now appears at +18 kHz and the sideband at +19.5 kHz. Check the exported file again using 9000 as the final argument. Both frequencies moved by the same amount, and the carrier no longer contributes to DC.

```sh
python3 check_heterodyne.py --check-output output.wav -9000
```

**Reference model.** At sample index n, define u(f,n) = exp(j2πfn/48000). The original S7 recording contains (6144 + j4096)u(9000,n) + j2048u(10500,n), rounded componentwise to signed PCM16. Multiplication by u(shift,n) adds the signed shift to both frequencies. Over the 768-sample record, projecting the output onto each translated frequency isolates its complex coefficient. The oracle allows for rounding the source and the exported samples. The fixture uses index time and has no hardware timestamps. [Verifier](check_heterodyne.py) and [fixture](two_tone.wav).

The SHA-256 of the original WAV is `9aa059cf4ea5a77fc545237283048c1c1d31c111d2460857ed9a41945954f94d`. Oleksiy Lukin and S7 contributors provide the fixture, diagram and verifier under GPL-3.0-or-later and this guide under CC-BY-4.0.

This original S7 exercise illustrates frequency translation from MIT 6.450, Fall 2006, chapter 6, checked December 3, 2026. [Channels, modulation, and demodulation](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/resources/book_6/).
