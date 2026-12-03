# SDR13 · Gray QPSK, 16-QAM and error vector magnitude

A square constellation can rotate by a quarter turn and still occupy the same set of points. Decode the labels and measure the error against known transmitted symbols to detect that rotation.

## Run the 16-QAM experiment

1. Copy the lab directory to a writable location and start Studio there. Run [the mapper](map.s7diagram) with its saved 16 ms profile. At 48,000 symbols/s, the two stereo PCM files supply 768 pairs of axis bits, one pair per step. Left is I and right is Q. Read each symbol word as **I sign, I inner, Q sign, Q inner**, most significant bit first. For each axis the ordered levels −3, −1, +1, +3 carry the Gray labels 00, 01, 11, 10.
2. Open [the receiver](receive.s7diagram) and run. The supplied **received.wav** matches the clean mapper output. To work with a changed transmitter, set the received source to **generated.wav** and keep the reference source on the known clean symbols. Inspect **Received constellation** in the Constellation / XY tab and **Reference RMS EVM** in the recorded scope. A clean run yields 16 points and zero reference error.
3. Set **Phase error** to π/2 radians, save a copy, reopen and rerun. The last point moves from (I,Q) to (−Q,I). All symbol words change. For each aligned group of 16 symbols the EVM is approximately √2, or 141.4%. The error scope also shows intermediate rolling windows, whose local symbol energy varies.
4. Restore zero phase. Set **Receiver gain** to the complex value [0.5, 0]. The observed grid shrinks, average EVM reaches 50%, and 12 of the 16 symbol words change. Compare a symbol with two inner coordinates to one with an outer coordinate.

**Output files.** Each stereo frame of **labels.wav** holds one integer Gray code per axis. Combine them as 4 × I code + Q code for the four-bit word. The mono **evm.wav** stores EVM × 10,000 as signed PCM integers. Divide a code by 100 to read percent. The observer uses the ratio directly. The FIR starts with zero history, so the first full 16-symbol window ends at sample index 15. Each graph step corresponds to one complex baseband symbol at the receiver decision instant.

## Switch to QPSK

In the mapper, change the inner-bit source to **qpsk_inner.wav** and **Normalize symbol energy** to [0.1767766952966369, 0]. This selects the inner level on both axes. Run it, then set the receiver input to **generated.wav**, the reference to **qpsk_reference.wav**, and **Inner boundary** to zero. Run at unity gain and zero phase. The constellation has four points with I,Q = ±0.25/√2 FS. Each axis sign carries one bit. The two-bit word is I sign followed by Q sign. In **labels.wav** the sign occupies bit one of each axis code. Repeat the half-gain experiment. All signs survive even though EVM reaches 50%.

## Measure energy, EVM and decision errors

Both alphabets use nominal mean symbol energy 0.25² FS². Before scaling, the equiprobable rectangular grids have mean energy 2 for QPSK and 10 for 16-QAM. Energy per bit is symbol energy divided by 2 or 4, respectively. At symbol rate, the simulation adds independent Gaussian noise of variance N₀/2 per real dimension.

The EVM branch subtracts the time-aligned known reference from each received complex sample, averages the squared magnitudes over 16 steps, takes the square root and divides by 0.25 FS. Its denominator is the nominal RMS amplitude of the full constellation. SER counts changed symbol words. BER counts changed bits across both axes. The verifier computes expected probabilities by integrating each Gaussian decision region, including errors that cross multiple levels.

```sh
python3 check_qam.py /path/to/s7runtime
```

The verifier reconstructs the clean fixture from its source labels, checks each EVM sample and decoded axis, and runs eight independent 2,048-symbol trials at each of 2, 4 and 6 dB Eb/N₀ for each alphabet. Each 16-symbol clean block enumerates the complete QAM grid. [Labels, fixtures and numeric checks](check_qam.py).

This original S7 exercise uses signal spaces, modulation and detection from MIT 6.450, Fall 2006, chapters 5, 6 and 8. The S7 diagrams, fixtures and verifier are provided by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. This guide uses CC-BY-4.0. [MIT lecture notes](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/pages/lecture-notes/).
