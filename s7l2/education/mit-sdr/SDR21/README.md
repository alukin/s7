# SDR21 · Recover OFDM data with two pilots

Estimate carrier frequency offset from a training prefix, then use two known pilots to measure a changing two-path channel on every data symbol. A pilot assignment error can reverse both recovered data symbols while leaving the frame strobe and frequency estimate apparently healthy.

1. Install the **s7spectral** plugin in the Studio and runtime plugin search path. Copy this lab to a writable directory and start Studio there. Open [the receiver](track.s7diagram) and run its saved 20 ms profile. The recorded stereo PCM stream uses I on the left and Q on the right at 48 ksample/s.
2. Open **Pilot equalization**. The first qualified data frame ends at input index 14. Subsequent frames end every six input samples. The EVM trace measures bin 1 against its known QPSK test symbol and holds the latest result between strobes. In **status.wav**, the left integer code is the frame-valid strobe and the right code is estimated CFO rounded to whole hertz.
3. Set **Swap pilot references** to 1, save a copy, reopen and rerun. Both assigned pilot signs reverse. The frame markers still appear and the CFO estimate still reads 725 Hz, but both data bins now have reversed polarity. Across the 158 data frames, RMS EVM rises from 0.0432% to approximately 200%.
4. Restore the pilot assignment. Change **Training prefix start** from 3 to 4 to test a one-tick error in the supplied boundary. The receiver uses a different pair of samples to estimate CFO and transforms misaligned windows. In the saved recording the resulting estimate is about −929 Hz. Inspect the data against the known reference when interpreting the status flag.

**Clock and training contract.** Each symbol has a two-sample prefix and four useful complex samples. The OFDM symbol rate is 8,000/s. The model takes the training boundary as an input parameter. The training waveform has nonzero amplitude and sufficient prefix coverage for its one-tick echo. At its final tick the receiver measures the principal phase difference between samples four ticks apart and multiplies by 48,000/(2π × 4) to obtain hertz. The unambiguous interval has width 12 kHz. Both training samples must exceed 0.001 FS. The oscillator applies the negative estimate from training onward. The pilot measurements include any remaining common phase.

**Channel estimates.** Natural-order bins 0 and 2 carry +0.125 FS and −0.125 FS, respectively. Divide each observed pilot by its assigned reference to get H[0] and H[2]. For the two-tap channel, h₀ = (H[0]+H[2])/2 and h₁ = (H[0]−H[2])/2. The two data gains are h₀−jh₁ and h₀+jh₁. The graph divides each observed QPSK value by its inferred gain using the complex conjugate and squared magnitude. Only complete data windows after accepted training with both inferred gain powers above 0.01 qualify. Missing training suppresses the run's data strobes. A deep fade can suppress a single frame.

| PCM output | Interpretation at a qualified tick |
| --- | --- |
| bin1.wav and bin3.wav | Equalized signed I/Q data, normalized by 32768 |
| pilot0.wav and pilot2.wav | Complex channel estimates, divided by 8192 to recover dimensionless gain |
| status.wav | Frame strobe and CFO in whole hertz |

**Scoring.** Each data axis has amplitude 0.0625 FS. Divide the RMS complex error by √2 × 0.0625 FS. The Studio scope measures known bin 1. The [verifier](check_pilots.py) scores both bins over all qualified frames and checks the two pilot gains with a direct four-point DFT. **reference1.wav** supplies the known bin-1 symbols to the EVM observer alone. The generated recording includes independent seeded data, evolving complex path gains and continuous carrier rotation. Tests cover positive, negative and zero CFO, different known start indices, swapped pilot references, misalignment, absent training and a single-frame null.

```sh
python3 check_pilots.py /path/to/s7runtime --plugin-dir /path/to/s7/plugins
```

The diagram, recordings and verifier are original work by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. This guide uses CC-BY-4.0. The experiment connects OFDM synchronization and channel estimation with MIT 6.973 lectures 17–21 and wireless channel models with MIT 6.450 chapter 9. [MIT 6.973 lecture index](https://ocw.mit.edu/courses/6-973-communication-system-design-spring-2006/pages/lecture-notes/) · [MIT 6.450 lecture notes](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/pages/lecture-notes/).
