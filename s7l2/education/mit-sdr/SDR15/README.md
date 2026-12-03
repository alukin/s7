# SDR15 · Measuring bit and symbol error rates

Use a known sequence to measure BPSK and QPSK at the symbol decision instant. The graph adds a finite recording of independently generated Gaussian noise to each axis, slices at zero and compares the result with the transmitted bits. A QPSK symbol with both axes wrong contributes two bit errors and one symbol error.

1. Copy the lab to a writable directory and start Studio there. Open [the counter graph](count.s7diagram) and run the saved 16 ms profile. Each step consumes one stereo symbol at 48 ksymbol/s. Left is I and right is Q. A positive sample represents bit one. Zero and negative values represent bit zero. QPSK words place the I bit first.
2. Open **Running error rates**. At the final sample the bit count is 56/1536 (3.65%) and the symbol count is 54/768 (7.03%). The counters include the current decision, so the denominator at sample index zero is already one symbol. **counts.wav** stores cumulative wrong bits on the left and cumulative wrong symbols on the right. **rates.wav** stores BER and SER in the same channel order as normalized PCM. The scope displays the floating-point ratios directly.
3. Set **Delay reference by one** to 1, save a copy, reopen and run. The receiver still sees the same signal and noise. Each decision now meets the preceding pair of reference bits, initialized to 00 before the first sample. The final counts rise to 788 wrong bits and 591 wrong words (51.30% BER and 76.95% SER). Restore zero to align the reference.
4. Change **Enable quadrature bit** from 1 to 0 to select BPSK. I carries one bit per symbol. The graph suppresses the transmitted Q axis, excludes Q errors and counts one processed bit per step. The two rate traces coincide. A BPSK error changes the entire one-bit word.

## Reproduce the noise sweep

Each active axis carries amplitude ±4096 in PCM units. At one sample per symbol the energy per bit is 4096² for both alphabets. Each independent real noise component has variance N₀/2. For γ = Eb/N₀, the ideal coherent bit-error probability is p = erfc(√γ)/2. QPSK has two independent bit decisions, so its symbol-error probability is 1 − (1 − p)². The symbol sampler assumes known carrier and timing.

The [verifier](check_rates.py) regenerates the two supplied PCM fixtures with Python's seeded Mersenne Twister. Data seed 1500 and Gaussian noise seed 15000 produce the 2 dB recording. Integer rounding occurs when noise enters the recording. Graph addition and thresholding use floating point. The exported counts are signed 16-bit integers, so each 2,048-symbol trial starts fresh and the verifier pools its final counts.

```sh
python3 check_rates.py /path/to/s7runtime
```

At each of 2, 4 and 6 dB the verifier runs eight seeded trials per alphabet. It checks each cumulative count and rate against independent sign decisions and reports 99.9% Wilson intervals. A separate four-symbol fixture exercises one-bit errors, a two-bit error and a decision exactly at zero.

The diagrams, fixtures and verifier are original work by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. This guide uses CC-BY-4.0. For the noise and decision-region models, see MIT 6.450, Fall 2006, chapters 7 and 8. [MIT lecture notes](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/pages/lecture-notes/).
