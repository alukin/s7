# s7spectral

The reference **third-party plugin**: it is built out of tree against the installed S7 SDK, exactly as an external plugin would be, and is used to test that path. It is deliberately not part of the main build.

## Elements

| Element | Inputs | Outputs | Parameters (defaults) |
|---|---|---|---|
| `WindowedFFT` | `in` (F64) | `peak_frequency_hz`, `peak_amplitude` (F64) | `fft_size` 1024 (power of 2), `hop_size` 512, `window_type` HANN (RECTANGULAR, HANN, HAMMING, BLACKMAN, BLACKMAN_HARRIS, NUTTALL) |

Once a full window is available, `WindowedFFT` reports the strongest non-DC
bin every `hop_size` samples at the graph's sample rate. It uses parabolic
interpolation of log magnitude when the selected bin is a local peak between
two neighbours. Amplitude is measured at the selected bin. The normalization
doubles real interior bins and counts Nyquist once.
[Quadratic interpolation of spectral peaks, Julius O. Smith](https://www.dsprelated.com/freebooks/sasp/Quadratic_Interpolation_Spectral_Peaks.html)

For these symmetric windows, coherent gain is the mean of the actual window
coefficients. The half-bin scalloping loss is the half-bin magnitude divided
by the DC magnitude, expressed in dB. Both depend on the window length.
[Harris, *On the Use of Windows for Harmonic Analysis with the Discrete Fourier Transform*](https://doi.org/10.1109/PROC.1978.10837)

### Correlation and whole-frame 2D processing (2026-11-30)

These follow published library definitions. The plugin's
`correlation_image_smoke` compares them with fixtures that
`tools/gen_element_reference_fixtures.py` writes from those libraries.

| Element | Inputs | Outputs | Parameters (defaults) | Definition |
|---|---|---|---|---|
| `CrossCorrelation` | `x`, `y` (F64 streams) | `out` F64 [2·max_lag+1], `valid` | `window` 64, `max_lag` 1, `hop` 1, `scaling` none (biased, unbiased, coeff) | MATLAB `xcorr(x, y, max_lag)` over the latest window: R(m) = Σ x[n+m]·y[n]; out[i] is lag i − max_lag; a positive lag means x is delayed relative to y. Checked against `numpy.correlate(x, y, "full")` |
| `ArgMax` | `in` F32/F64 [length] | `index`, `value` (F64) | `length` 3, `element_type` F64, `index_offset` 0 | the first largest element, as `numpy.argmax`; after `CrossCorrelation` use `index_offset` = −max_lag to get the lag |
| `Conv2D` | `in` U8/F32 [rows, cols] | `out` F32, or U8 Gray8 | `rows`, `cols`, `kernel` [[1]], `mode` same (full, valid), `boundary` fill (wrap, symm), `fill_value` 0, `input_type` U8, `output_type` F32 | `scipy.signal.convolve2d(frame, kernel, mode, boundary, fillvalue)`; U8 output is rounded half-even and saturated |
| `FFT2D` | `in` U8/F32 [rows, cols] | `out` C32, F32 or U8 Gray8 | `rows`, `cols`, `input_type` U8, `norm` backward (ortho, forward), `shift` true, `output` magnitude (complex, log_magnitude_u8) | `numpy.fft.fft2` with `numpy.fft.fftshift`; log_magnitude_u8 is 255·log(1+\|X\|)/log(1+max\|X\|) for display (Gonzalez & Woods, *Digital Image Processing*, log transform); FFTW, single precision |

`CrossCorrelation`'s `window`, `max_lag` and `hop` are counted in samples, not seconds: they fix the shape of the output array when the element is created, as `VectorFFT` and `VectorPSD` take their sizes in samples. The run rate converts a lag to time (lag / rate).

Sources:
- MATLAB `xcorr`: https://www.mathworks.com/help/signal/ref/xcorr.html
- `scipy.signal.convolve2d`: https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.convolve2d.html
- `numpy.fft`: https://numpy.org/doc/stable/reference/routines.fft.html

## Build

Requires FFTW3 single precision (`libfftw3-dev`, pkg-config module `fftw3f`).

```bash
cmake --install <s7-build> --component s7sdk --prefix <sdk>
cmake -S s7spectral -B <plugin-build> -DCMAKE_PREFIX_PATH=<sdk>
cmake --build <plugin-build>
./build/s7runtime/s7runtime --plugin-dir <plugin-build> ...
```

`ctest -R s7spectral_sdk_smoke` runs these steps in the build tree and checks the loaded element.

## Reusable analysis and Fourier coefficient

`analysis.hpp` now exposes Qt-free, bounded processors for a portable radix-2
complex transform, single-pulse frequency-response estimation and periodic-Hann
STFT amplitude coefficients. Complex results remain authoritative. Single-pulse
response divides by the actual pulse height, retains delay, and applies neither
one-sided doubling nor Hann taper. It requires zero pre-pulse output, exactly
one nonzero input sample and a finite paired record of at most 65,536 samples.
A finite record does not establish decay or LTI behaviour by itself.

`FourierCoefficient` is a rate-following scalar-input element with C64
`coefficient` and F64 `updated` outputs. Parameters are `frequency_hz` (10),
`window_time` (1 second), and `hop_time` (0.5 seconds). Durations must be exact
whole samples at the adopted graph rate. The rectangular-window coefficient
uses peak-tone normalization: 2/N except at DC/Nyquist, where it is 1/N. Phase
is relative to the first window sample. Results hold between updates; the
updated flag distinguishes a new result. Use explicit complex-component
adapters for Studio observation. This element has direct feedthrough.

The processor headers install with the package and are usable without loading
its plugin. `ctest --test-dir <plugin-build> --output-on-failure` checks an
independent DFT, pulse gain/delay, STFT amplitude and element update timing.
Studio uses these same processors in its impulse-response and time-frequency
windows. See `docs/STUDIO_ANALYSIS_TESTING.md` in the main project.
