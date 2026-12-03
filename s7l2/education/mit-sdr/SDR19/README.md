# SDR19 · Estimate and equalize a two-path channel

A delayed copy of the previous symbol adds to the current one. Estimate the direct and delayed gains from a known training sequence, then use them to remove the echo from an unknown payload.

1. Copy this lab into a writable directory and start Studio there. Open [the equalizer](equalize.s7diagram) and run its saved 16 ms profile. Each stereo frame in **received.wav** is one complex symbol at 48 ksymbol/s. Both axes carry signs at ±0.125 FS before the channel. The channel has real coefficients shared by I and Q, a direct gain of 1 and a one-symbol echo gain of 0.625.
2. Open **Equalization**. The received I trace has four levels because the echo can reinforce or oppose the current symbol. After training, the output settles to the original two levels. The training result appears at index 64. Compare the traces after sample 256 to exclude the initial inverse-filter transient.
3. Set **Enable equalization** to 0, save a copy, reopen it and rerun. The output trace now follows the received samples. Over indices 256–767 the RMS error per axis changes from zero at PCM resolution to 62.5% of the transmitted axis amplitude.
4. Inspect the output recordings. **taps.wav** contains the direct and echo estimates multiplied by 4096 and rounded to signed PCM integers. **status.wav** is one when the training solution supports a stable causal inverse. It remains one when the operator selects bypass. **recovered.wav** contains the selected I/Q output. Before training or when the solution is unusable, the graph passes the received samples through.

**Training.** The input model is y[n] = h₀x[n] + h₁x[n−1] + v[n]. The mono **pilot.wav** supplies 65 known I signs, followed by zeros throughout the unknown payload. Training uses 64 observations at indices 1–64, so both pilot values in each row are known. Dividing received I by the nominal axis amplitude puts it in sign units. Both training columns have mean square one. Their cross-correlation ρ and the two correlations with received I give a 2×2 normal equation with diagonal entries one and off-diagonal entries ρ. The graph solves it and holds the coefficients at the end of training. If the determinant falls below the configured numerical threshold, status stays zero.

**Equalization.** The linear inverse computes x̂[n] = (y[n] − h₁x̂[n−1])/h₀ on each axis. Its one-sample delay stores the previous estimate. The graph checks |h₁| < |h₀| before applying this inverse. During training its previous estimate follows the raw input. Once training ends, the effect of that initial condition decays by the factor |h₁/h₀| each symbol.

**Ill-conditioned channel.** With taps (1, −127/128), the signal gain at DC is 1/128 while the Nyquist-frequency gain is 255/128. Inversion therefore strongly amplifies low-frequency disturbances. The verifier applies identical seeded noise of standard deviation 32 PCM codes to this channel and to the saved channel. Over the final 512 samples the normalized RMS errors are about 11.70% and 1.00%, respectively. A separate constant-sign training sequence makes the training matrix singular. Another case has a stronger echo than direct path. The graph reports an unusable inverse and passes through the received samples in both cases.

```sh
python3 check_channel.py /path/to/s7runtime
```

The [verifier](check_channel.py) reconstructs the original I/Q recording, fits the two taps by orthogonalizing the training columns, checks that the residual is orthogonal to both, and checks every output against convolution with the inverse impulse response. The observation point assumes recovered symbol timing and a constant real channel throughout the recording.

The diagram, fixtures and verifier are original work by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. This guide uses CC-BY-4.0. The exercise relates to practical communications, wireless channels and channel estimation in MIT 6.973 lectures 2 and 20–21 and to wireless channel models in MIT 6.450 chapter 9. [MIT 6.973 lecture index](https://ocw.mit.edu/courses/6-973-communication-system-design-spring-2006/pages/lecture-notes/) · [MIT 6.450 lecture notes](https://ocw.mit.edu/courses/6-450-principles-of-digital-communications-i-fall-2006/pages/lecture-notes/).
