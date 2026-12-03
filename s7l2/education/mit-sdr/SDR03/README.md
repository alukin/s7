# SDR03 · Windowed power spectral density

Open [the saved periodogram](periodogram.s7diagram) in Studio with the s7spectral plugin available. Each graph step replays one 64-sample complex block into **Hann periodogram**. At the nominal 64 kHz sample rate, the block represents 1 ms. Each row is a measurement of the same original synthetic fixture.

The block contains a 0.5 full-scale tone at +7.25 kHz and a 1/64 full-scale tone at −14 kHz. Components are rounded to signed PCM16 codes and stored in the diagram in full-scale units. The strong tone falls between bins. Its energy spreads across neighbouring frequencies, so its maximum bin alone understates its power.

1. Open **Signed PSD waterfall** and run the 128-step profile. Find the strong band near +7 kHz and the weaker band at −14 kHz. The separation in tone power before windowing is about 30.1 dB.
2. Compare the bins below with the colour scale. PSD is in full-scale squared per Hz. To recover the window-weighted mean-square signal power, sum the **linear** bins and multiply by the bin width, 1,000 Hz. The result is approximately 0.250243.
3. Select **Hann periodogram**, press **F4**, change **sample_rate_hz** from 64000 to 128000, and rerun. This deliberately mislabels the original recording. The physical frequencies on the axis double and each density falls by 3.0103 dB. The integrated power stays the same. Restore the fixture rate before interpreting the plot.

| Signed bin | Frequency at 64 kHz | PSD in dB relative to 1 FS²/Hz |
| ---: | ---: | ---: |
| +6 | +6,000 Hz | −47.68 |
| +7 | +7,000 Hz | −38.13 |
| +8 | +8,000 Hz | −41.06 |
| −14 | −14,000 Hz | −67.89 |

At full simulation speed Studio may display only the final row. The status line reports the number of replaced rows. All rows in this exercise replay the same block.

The periodic Hann window has weight sum 32 and squared-weight sum 24. Its equivalent noise bandwidth is 1.5 bins, or 1,500 Hz. A tone-amplitude calibration followed by division by one bin width would overstate density by 1.76 dB. The direct reference instead divides the squared magnitude of each windowed DFT coefficient by the sample rate times 24.

The original S7 fixture has SHA-256 `2f892f94b19bb20513b5bf0ce9fb8d868f01e9b66a5535da6f31637ad636e101` when encoded as 64 interleaved little-endian signed PCM16 I/Q pairs. The repeated rows have model-step positions. Physical acquisition timestamps are unavailable. The Fourier and noise topic mappings are in the [source ledger](../SOURCES.md).
