# SP16 — What does a filter do to a picture?

**60 minutes · Prerequisites: [SP05](../SP05-convolution/README.md), [SP08](../SP08-dft-leakage/README.md).**

**Your question:** a picture is a two-dimensional signal. What do a 3×3
smoothing kernel and an edge kernel do to it, and what does its 2D DFT look
like when an object in it moves?

## The model

One step is one whole frame; the graph runs at 4 frames per second. Every
frame is a 32×32 Gray8 array (rows = height, columns = width, values 0–255).

| Signal | Element | Definition |
| --- | --- | --- |
| Input | `pattern` (`TestPatternFrame`, 32×32, gray8) | f[r, c] = 208 if ⌊r/2⌋ + ⌊c/2⌋ is odd, else 32 (2×2-pixel checkerboard); column (n − 1) mod 32 of frame n is a white bar, 255 |
| Low-pass | `blur` (`Conv2D`, kernel [1 2 1]ᵀ[1 2 1]/16, same, zero fill) | g = f ∗ k, rounded half-to-even to 0–255 |
| Edges | `edges` (`Conv2D`, kernel [[0, −1, 0], [−1, 4, −1], [0, −1, 0]], same, mirrored border) | the negative Laplacian, saturated to 0–255 |
| Spectrum | `spectrum` (`FFT2D`, backward norm, shifted, log_magnitude_u8) | X[k, l] = Σ f[r, c] e^(−2πi(kr + lc)/32); displayed 255·log(1 + \|X\|)/log(1 + max\|X\|), zero frequency at the centre (16, 16) |

`Conv2D` is `scipy.signal.convolve2d(frame, kernel, mode, boundary,
fillvalue)`: the kernel is flipped (true convolution; both kernels here are
symmetric, so it does not matter). `FFT2D` is `numpy.fft.fft2` followed by
`numpy.fft.fftshift`, computed in single precision. See the s7spectral
element table in `s7spectral/README.md` of the source tree.

## Predict, then run

**Low-pass.** Every interior pixel sees a 3×3 patch of the checkerboard; the
weighted average is 98 or 142 (mean 120, the image's average away from the
bar): the contrast falls from 176 to 44. At the border, zero fill invents
black pixels outside the picture: in the last frame the top-left pixel, 32
in the input, becomes 9·32/16 = **18**, part of a dark ring that is not in
the picture.

**Edges.** Inside a uniform 2×2 block the response is 0; it is positive on
the bright side of every boundary and saturates at 255 next to the bar. The
mirrored border adds no false edges. In the last frame the displayed values
are only 0, 47, 129, 176, 223 and 255 (negative responses are clipped to 0).

**Spectrum.** By separability, the checkerboard (period 4 in each direction)
puts energy only at frequencies k, l ∈ {0, ±8} of 32, and the bar (one column,
constant down the rows) only in rows k = 0 and k = ±8. Exactly **96 bins** are
nonzero:

| Bins (shifted row, column) | \|X\| | Displayed |
| --- | --- | --- |
| (16, 16): zero frequency = sum of all pixels | 127 200 | 255 |
| (8, 8), (8, 24), (24, 8), (24, 24): the checkerboard | 43 670.7 | 232 |
| rest of row 16 (k = 0): the bar | 4 320 = 135·32 | 182 |
| rest of rows 8 and 24 (k = ±8) | 1 991.2 | 165 |
| everything else | 0 | 0 |

**Moving the bar changes nothing in the magnitude**: a shift multiplies X
by a phase e^(−2πi l b/32) (the shift theorem), so the four views move
differently — the input and filtered frames move, the spectrum stands still.

Open [sp16_image_filtering.s7diagram](sp16_image_filtering.s7diagram), run **8 s at 4 Hz** (32 frames: the
bar sweeps once across) and open the four **Video Player** windows.

## Change one thing: the border

Select `blur`, press F4, set fill_value 0 → 120 and rerun. Predict: the dark
ring disappears; the top-left pixel becomes (9·32 + 7·120)/16 = 70.5, which
rounds half to even to **70**; the interior is unchanged. Padding is a modelling decision: zero, a constant,
wrap-around (periodic, as the DFT assumes) or mirror each invent different
pixels outside the picture. Undo the edit.

## Failure experiment

Set `pattern` width 31 (leave `blur` at 32 columns) and run: Studio refuses
the graph, because a [32, 31] frame does not fit a [32, 32] input. Frame
shapes are part of the type; nothing is cropped or padded silently.

## Verification

`s7tests/education_estimation_smoke.cpp` loads the s7spectral plugin
(`Conv2D`, `FFT2D`) and runs the saved diagram:

- **Input:** every pixel of frames 1, 2 and 32 equals the checkerboard-and-bar
  definition above.
- **Filters:** `blur` and `edges` equal an independent direct 2D convolution
  (zero fill / mirrored border), rounded half-to-even and saturated —
  **exactly**, since every kernel weight is a binary fraction; `blur` again
  with fill 120.
- **Spectrum:** a copy of the diagram with `output` = magnitude is compared
  with an independent direct (separable) 2D DFT, within 2e−6 of the largest
  bin (FFTW single precision), with the 96 nonzero bins and their values
  above, and the magnitude of frame 2 equals that of frame 1 (shift theorem);
  the saved log display matches the formula within one grey level.
- **Library cross-check:** frame 1's blur, edges and magnitude agree with
  `scipy.signal.convolve2d` and `numpy.fft.fft2` in the fixture written by
  `tools/gen_education_estimation_fixtures.py`.
- **Failure case:** the 31-column pattern is refused by the validator.

The test is skipped (exit 77) when the s7spectral plugin is not built.

```bash
ctest --test-dir build -R '^s7tests_education_estimation_spectral$' --output-on-failure -V
```

Status: `studio-verified` on Linux, reviewed and frozen for 0.2.0 on 2026-12-01; headless and automated Studio checks passed
on 2026-11-30 ([development evidence](../../EVIDENCE.md), "Later labs");
installed-package and release-candidate checks are open.

## Extension

Change the `blur` kernel to the 3×3 box (all 1/9) and predict the interior
values; which pixels now round differently, and why can 1/9 not be stored
exactly? Then change `edges` boundary to `fill` and explain the bright frame that
appears.

## Limitations

- Synthetic static pattern only; no camera, no video file, no colour.
- U8 display saturates and rounds: the Video Player shows a picture, the
  test checks the numbers.
- The log display rescales every frame by its own maximum; do not compare
  grey levels between differently scaled frames.

## Sources

[MIT 6.3000 (Fall 2026) lecture: 2D Fourier transforms 1](https://sigproc.mit.edu/_static/fall26/lectures/2D_Fourier_Transforms_1-handout.pdf),
recitations [2D convolution](https://sigproc.mit.edu/_static/fall26/recitations/2D_Convolution-handout.pdf)
and [filtering images](https://sigproc.mit.edu/_static/fall26/recitations/Filtering_Images-handout.pdf),
from the [course calendar](https://sigproc.mit.edu/fall26/). The
log-magnitude display is the log transformation of R. C. Gonzalez and
R. E. Woods, *Digital Image Processing* (Pearson), cited as a topic reference;
no edition or page has been checked. Definitions:
[`scipy.signal.convolve2d`](https://docs.scipy.org/doc/scipy/reference/generated/scipy.signal.convolve2d.html),
[`numpy.fft.fft2`](https://numpy.org/doc/stable/reference/generated/numpy.fft.fft2.html).
This original S7 experiment illustrates the topic; it does not reproduce an
MIT problem. Diagram/generator: CC0-1.0; guide: CC-BY-4.0.

[Return to the learning route](../../index.md).
