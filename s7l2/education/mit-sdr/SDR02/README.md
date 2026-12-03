# SDR02 · Sampling an 18 kHz carrier

Compare two synthetic quadrature recordings of the same carrier. Each file contains 768 signed PCM16 pairs ordered I then Q, with amplitude 8,192 codes and zero initial phase. At 48 kHz the phase advances by 3π/4 per sample. At 24 kHz it advances by 3π/2, which gives exactly the same samples as a clockwise advance of π/2. Both diagrams mix the samples with a −3 kHz complex oscillator.

1. Launch Studio from this directory and open [the 48 kHz diagram](sampling_48000.s7diagram). Open **Signed baseband spectrum** and run. Expect +15 kHz after mixing.
2. Open [the 24 kHz diagram](sampling_24000.s7diagram) and repeat. The sampled carrier aliases to −6 kHz and the mixer moves it to −9 kHz. Moving a tone to baseband after sampling preserves any alias already present in the capture.
3. In each diagram select **Frequency shift**, press **F4**, set **shift_hz** to zero and rerun. The two peaks now identify the sampled carrier directly at +18 kHz and −6 kHz. The 512-bin viewer spans the signed Nyquist interval for the selected rate. Compare the WAV channel values at the same physical instant by pairing every second high-rate sample with one low-rate sample.

The low-rate run lasts 32 ms and the high-rate run lasts 16 ms. Each run writes both components to `output.wav`. These original S7 fixtures model ideal point sampling, without an analog anti-alias filter or gaps. Physical acquisition timestamps do not apply. The SHA-256 digests are `50b22e3c66526ba423f70e3f8b119ad26068a42b3c2c2759b3d408f0cf36e0b1` at 48 kHz and `cf8f1302ae7f675b1eb12bb5931db4be2db302e8711dbc29182e41e6a931c336` at 24 kHz. For background see the Fourier and waveform chapters in the [source ledger](../SOURCES.md).
