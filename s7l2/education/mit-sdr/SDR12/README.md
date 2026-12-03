# SDR12 · BPSK and four-level PAM

Recover signed symbols by projecting a complex waveform onto the receiver's carrier. A 180° reference error preserves the four visible constellation locations but reverses which symbols they represent. Use the known symbol sequence to distinguish the two cases.

1. Copy the lab to a writable directory, start Studio there and open [the transmitter](modulate.s7diagram). Run the saved 16 ms profile. Each symbol lasts eight samples at 48 kHz. The first eight symbols use BPSK levels −1 and +1. The next eight use four-level PAM. This block repeats six times. Each signed level multiplies a 12 kHz complex carrier by 1/16 full scale.
2. Run [the coherent receiver](detect.s7diagram) on the supplied **carrier.wav**. To use your own transmitter output, set **Received I/Q** to **generated.wav**. Open the live scope and select its constellation tab with I horizontal and Q vertical. Expect four points at I = −3/16, −1/16, +1/16 and +3/16 FS, all at Q = 0.
3. Read **output.wav** at zero-based sample indices 7, 15, 23 and so on. Channel one contains the eight-sample mean projection in PCM codes. Channel two counts the decision boundaries exceeded (−4096, 0 and +4096 codes). Indices 0 through 3 label increasing amplitudes. For Gray-coded PAM these map to 00, 01, 11 and 10. For BPSK use the sign alone, with indices 2 and 3 indicating a one.
4. Set **Receiver reference** phase to π radians, save a copy, reopen and run. The first transmitted symbol (−1) now decodes as +1. Predict the first four decisions before inspecting the recording. The unordered cloud looks the same because the points are symmetric.

**Energy and noise.** In discrete PCM units let A = 2048. Each rectangular symbol has energy 8(A × level)². Equiprobable BPSK has mean bit energy 8A², and equiprobable four-level PAM has mean bit energy 20A². Add independent Gaussian noise of variance N₀/2 to each I and Q sample. Coherent averaging reduces the projected variance by a factor of eight. The verifier integrates that Gaussian density over every decision region and weights each possible error by its Hamming distance. It checks eight independently seeded trials at each of 2, 4 and 6 dB Eb/N₀. Symbol timing and carrier frequency are known.

Run the numeric check with the installed runtime.

```sh
python3 check_pam.py /path/to/s7runtime
```

The original S7 symbol and I/Q fixtures use signed 16-bit PCM, sample-index timing and initial carrier phase zero. The verifier reconstructs both fixtures from the signed sequence and the four exact carrier states. The diagrams, verifier and fixtures are provided by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. The guide uses CC-BY-4.0.

The signal-space projection and carrier model correspond to chapters 5 and 6 of MIT 6.450, Fall 2006. Chapters 7 and 8 give background for the noise and detection extension. [MIT lecture notes](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/pages/lecture-notes/).
