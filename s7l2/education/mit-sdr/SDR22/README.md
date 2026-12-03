# SDR22 · Compare a finite I/Q link with a calibrated cable bench

Run Studio from this directory, open [the bench](bench.s7diagram), open **RX spectrum**, and run for 32 ms. The graph replays the same known burst on every run. The channel applies a complex gain of 0.25 and a +750 Hz offset before the receiver quantizes to stereo PCM16. The exported **output.wav** contains all 1,536 received pairs. This simulation uses files throughout.

1. Find the final pilot at +3,750 Hz. Its input amplitude is 0.25 FS. The expected output is 0.0625 FS, or −24.08 dBFS. The expected digital amplitude gain is −12.04 dB.
2. Edit **Channel CFO** to −1,500 Hz, save a copy and run again. The spectral peak moves to +1,500 Hz. Score the signed frequency offset, pilot level and QPSK error with the command below, supplying the edited offset as the last argument.
3. Compare an aligned cable capture using the procedure below. Keep the simulated result and the physical measurement in separate records.

```sh
python3 check_bench.py --check-output output.wav -1500
```

## Reference waveform and comparison

The [TX reference](tx.wav) contains 512 known QPSK samples with I and Q independently selected from ±8,192 PCM codes (Python Random seed 722, I first), followed by 1,024 samples of a +3 kHz tone of amplitude 8,192 at 48 kHz. The tone starts at zero phase. The left channel is I and the right is Q.

The [verifier](check_bench.py) strips the known tone from the RX pilot, estimates CFO from the phase of the sum of adjacent complex products, derotates the whole recording and fits one complex gain on the pilot. It measures normalized RMS EVM on the separate QPSK segment. Its digital pilot power uses mean squared complex magnitude relative to 32768². The exact simulation check compares every output pair with the independently rotated TX fixture, allowing one final PCM rounding. Running the script with an absolute runtime executable path also exercises both offset signs, receiver overload, absent signal, capture alignment and the instrument-level comparison.

## Calibrated cable comparison

Use the [hardware profile and evidence record](../HARDWARE_PROFILES.md) for a terminated, characterized fixture. Record the instrument, dated calibration, reference planes, center frequency, settings, uncertainty and measured path loss. Before connecting the receiver, establish the maximum TX level into a suitable terminated measurement setup. Use a conservative receiver input limit from the qualified hardware profile. Record these numeric fields in a JSON object.

| Field | Measurement |
| --- | --- |
| tx_peak_upper_dbm | Upper bound on peak output at the TX reference plane for the intended settings, including transients |
| path_loss_db | Positive insertion loss between the reference planes at the test frequency |
| combined_uncertainty_db | Conservative total level and loss error allowance in dB |
| receiver_limit_dbm | Maximum permitted input for this bench setup |
| tx_pilot_dbm | Measured average pilot power at the TX reference plane |
| rx_pilot_dbm | Independently measured average pilot power at the RX reference plane |

Check the first four fields before a cable run. The checker requires a positive margin after subtracting path loss and adding uncertainty. A successful calculation alone cannot verify connections, calibration or device shutdown.

```sh
python3 check_bench.py --check-budget calibration.json
```

For an operator-authorized run, coordinate a bounded TX burst with RX on an independent device. Start capture first and keep it running through TX shutdown. Preserve the accepted TX and delivered RX frame counts, read-back settings, instrument waveform and power trace. Verify disappearance of RF output after normal completion and after cancellation in the terminated setup. Record the observed stop interval and any samples emitted during drain. An accepted provider frame count alone cannot establish radiated or delivered power. See the [hardware runner and cancellation contract](../../../docs/HARDWARE_IO.md).

Use independently established burst alignment and consistent gain with AGC disabled. If hardware requires another rate, document the TX interpolation, RX conversion to 48 kHz, occupied bandwidth, filter delay and alignment alongside the original recordings. Enter the two measured pilot powers before comparison. The residual is measured RX power minus the power predicted from measured TX pilot power and characterized loss. The script rejects a residual outside the stated uncertainty, either ADC component reaching a PCM rail, or a missing pilot. Inspect the reported EVM against the bandwidth and noise of the actual fixture. A digital gain in dB and an instrument reading in dBm describe different quantities.

```sh
python3 check_bench.py --compare-cable capture.wav --start ALIGNED_SAMPLE --calibration calibration.json
```

These commands operate on saved files. The shipped fixture provides SIM and I/Q replay evidence. Calibrated cable, cancellation at the RF output and optional OTA measurements require a separately recorded operator run.

MIT 6.S965 provides the practical lab context. This procedure, diagram and recording are original S7 material. [Course source map](../SOURCES.md). The guide uses CC-BY-4.0. The diagram, recording and verifier use GPL-3.0-or-later, Oleksiy Lukin and S7 contributors.
