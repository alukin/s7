# AU11 · FFT convolution and spectral filtering

Open [the diagram](convolve.s7diagram) from a writable copy of this directory with the s7spectral plugin loaded. Open **FFT output and block completion** and run the 20 ms profile. The stereo output file contains a direct FIR on the left and the same impulse response applied by FFT convolution on the right.

1. At 48 kHz the saved filter averages the current sample and the sample four ticks earlier. At 6 kHz those samples have opposite phases and cancel. At 1.5 kHz the gain is cos(π/8), about 0.924. Inspect both tone segments and the adjacent positive and negative impulses near the start.
2. The plugin collects eight new samples per block. Each 16-point transform includes eight previous samples, initially zero. Multiplying by the tap spectrum implements circular convolution. Only the final eight inverse-transform samples are kept, because each has enough history for the five-tap FIR. The first result appears at tick 7, counting from zero.
3. Change **block_size** to 4, save a copy, reopen it and run again. The scope now pulses every four samples. The filtered waveform arrives three ticks behind the direct FIR (62.5 µs), down from seven (145.8 µs). With the same FFT size, this doubles the transform pairs per second. Physical device buffering adds its own latency.
4. Inspect the isolated negative impulse at tick 925. Its last tap appears on the left at 929 and on the saved right channel at 936. The fixture supplies enough trailing zeros for the filter tail and block delay. Ending the capture at the last input impulse would lose both delayed contributions.

The [verifier](check_convolution.py) compares the whole render with direct convolution to within half a PCM count. An independent quadratic DFT checks the small blocks around the signed impulses. Additional profiles use single-sample blocks and an asymmetric nine-tap filter with seven new samples per transform. Disjoint circular filtering gives a 7,000-count error at tick 11. A transform too short to hold the valid block and required history fails validation during element construction.

Run the headless check from the build tree with the SDK fixture enabled.

```sh
ctest --test-dir build-release -R '^s7io_audio_fft_convolution$' --output-on-failure
```

The measurements describe the finite file graph. Live device latency and sustained processing capacity require separate measurements. The lecture mapping is in the [course sources](../SOURCES.md).
