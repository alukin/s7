# AU12 · Guitar pedalboard

Open [the pedalboard](pedalboard.s7diagram). Run the 100 ms profile and open **Dry and pedalboard**. Input channel 0 carries three signed markers and a synthetic plucked string. Input channel 1 carries a synthetic control sweep for the fixture test. The left output is the dry instrument for comparison. The right output is the pedalboard. A user-owned 48 kHz stereo PCM16 recording can replace the fixture. Adjust the profile duration and WAV sink frame count together for longer material.

## Play the chain

1. Set **Master mix** to zero, save a copy, reopen it and run. Both output channels now agree sample for sample. Return it to one. Each stage has its own mix between zero (bypass) and one (fully wet). Try drive alone, tone alone and echo alone before enabling all three.
2. **Drive** applies 3× gain and clips at ±0.5 full scale. **Tone** averages the current and two previous samples with weights ¼, ½, ¼. **Echo** sums ¾ of the current signal and ¼ of the signal 480 samples earlier. Stage bypass keeps the filters running so their histories stay current.
3. At the positive impulse at index 768, bypass and drive peak immediately. Tone moves the peak by one sample (20.83 µs). Echo alone adds a repeat at +480 samples (10 ms). The combined chain peaks at +1, with its repeat peak at +481. These offsets describe the effect itself.

## Fixture measurements

For the synthetic crossfade check, set **Master mix** to zero and **Expression depth** to one. The second WAV channel sweeps between bypass and processed sound during the run. The graph clamps the target mix to [0, 1] and moves 1/64 of the remaining distance each tick. A new run starts dry. A step to fully wet reaches 99% after 293 samples (6.10 ms). The saved profile has expression depth zero.

Run the regression from the source directory. It compares every PCM sample with an independent model of the ten profiles, then repeats them through the same graph with fixture-device boundaries. Signed PCM16 covers both endpoints of the input range. Floating-point stress cases inject subnormal and extreme drive gains and a NaN inside the effect path. The saved saturating output converts the NaN to silence on the wet channel. Selecting fault-on-overflow instead reports the invalid conversion.

```sh
ctest --test-dir build-release -R '^(s7io_audio_pedalboard|s7audio_pedalboard_duplex)$' -V
```

The duplex test compares all 4,800 output frames with the file render for capture chunks of 1, 7 and 31 frames. It then profiles bypass, each effect and the combined chain at periods of 32, 128 and 512 frames. The fixture measures host time from the end of each capture read to completion of the corresponding playback write. It includes graph stepping and buffer handling. The fixture runs unpaced with four periods of configured queue capacity. CPU percentage is process CPU time divided by elapsed run time. A deliberately stalled run pauses its worker for two periods. Playback underflow and mid-run cancellation are injected separately and checked for terminal status and closed streams.

A native Fedora 45 run on an AMD Ryzen 7 4700U with GCC 16.2 produced the following results at 48 kHz and 128 frames per period. Each row covers one 100 ms signal and 38 worker batches. The final batch is partial.

| Mix | Service p50 (µs) | p95 (µs) | p99 / max (µs) | Batches over 2.667 ms | Emergency frames |
| --- | ---: | ---: | ---: | ---: | ---: |
| Bypass | 27.1 | 36.8 | 40.5 | 0 | 0 |
| Drive | 27.2 | 28.6 | 41.1 | 0 | 0 |
| Tone | 27.2 | 38.1 | 41.6 | 0 | 0 |
| Echo | 27.9 | 34.3 | 41.9 | 0 | 0 |
| Combined | 28.6 | 41.6 | 90.7 | 0 | 0 |
| Combined, injected stall | 74.2 | 92.6 | 5495.5 | 1 | 0 |

The combined fixture run took 1.27 ms of wall time at 96% process CPU. The stalled run took 7.86 ms at 31%. The stall exceeded the worker budget while preserving samples in the unpaced fixture. For a 512-frame physical PortAudio period the configured four-period startup prefill alone is 42.67 ms. That profile cannot meet a 10 ms input-to-output target. Analog loopback latency, real dropouts and sustained host load still require a physical trial.

## Prepare a finite device run

The same graph can use an explicitly selected duplex interface. Connect the guitar to a suitable instrument input on channel 0 and start with monitored output at a low level. Leave **Expression depth** at zero and set each effect mix in the diagram before running. Use the device selector reported by `s7hw --devices portaudio`. Generate a new diagram and check it offline. The default device profile is bypass.

```sh
python3 check_pedalboard.py --device-diagram "$device_selector" bypass.s7diagram --period 128
s7hw --check bypass.s7diagram
```

For a physical trial, explicitly start a bounded run using `s7hw --run bypass.s7diagram --frames 48000`. Generate fresh diagrams with `--profile drive`, `tone`, `echo` and `combined` for the other routes. Record bypass and each active route with the same independent analog reference. Retain the returned frame counts, emergency output, device-reported latencies, repeated physical lag distribution and service/load settings in the [audio verification matrix](../VERIFICATION_MATRIX.md). The BOMGE cable-loopback results are recorded there. The maintainer accepted the [live guitar check](../../../docs/HARDWARE_IO_LIVE_TESTS.md#bomge-live-guitar-acceptance-2026-12-15) for 0.3.0.
