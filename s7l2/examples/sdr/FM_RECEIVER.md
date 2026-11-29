# Listen to a local FM station with SoapySDR

Open the [FM stereo receiver](fm_receiver.s7diagram) in Studio. It is tuned to
**88.7 MHz**, Українське Радіо — Чернігівська хвиля,
on RX channel 0 of the LibreSDR at `ip:analog.local`. Earlier receiver tests
found a strong signal and stable 19 kHz stereo pilot at this frequency; a
second tested station, Армія FM at **100.6 MHz**, was weaker.

1. Connect an FM antenna to the receiver's RX input. Build with SoapySDR and
   PipeWire enabled and install the SoapySDR module for your radio.
   This setup uses [SoapyPlutoSDR](https://github.com/pothosware/SoapyPlutoSDR).
2. To use the second LAN receiver, change **SoapySDR RX** → `device` to
   `driver=plutosdr,uri=ip:analog1.local`. For a different radio, use
   `s7hw --devices soapy` and adapt the antenna, bandwidth and gain options to
   those the driver supports. To change station, set the string-valued
   `options.frequency_hz` to the station's frequency plus 150 kHz, in Hz
   (88.85 MHz for 88.7 MHz). The station then arrives at −150 kHz, and the
   `tune` FrequencyShifter (+150 kHz) moves it back to 0 Hz.
3. **Stereo playback** uses the default PipeWire output. Edit the sink's `device`
   to select a specific PipeWire node, or choose the `portaudio` backend and
   select a stereo device with `s7hw --devices portaudio`.

In Studio, press **F5** and accept **Run Configuration** with the **672,000 Hz**
model step rate. The diagram starts in **Run continuously until stopped** mode.
Press **Shift+F5** to stop playback. The radio paces the graph.

To listen from the command line, run these commands from the repository
directory. Press Ctrl+C to stop sooner.

```sh
build-release/s7hw --check examples/sdr/fm_receiver.s7diagram
build-release/s7hw --run examples/sdr/fm_receiver.s7diagram --frames 40320000
```

Use `s7hw` directly if installed. The check runs offline. The run configures
the receiver and sends live audio to the selected output. The frame count
is in RF samples. Hardware tuning changes can persist after the run.

The radio tunes 150 kHz above the station, so the station arrives at
−150 kHz. A zero-IF receiver's DC offset and LO leakage stay at 0 Hz, outside
the station. The `tune` FrequencyShifter (+150 kHz) moves the station to 0 Hz. The graph
then filters and downsamples the I/Q from 672 kS/s to a 336 kHz complex IF:
the `channel` Resampler declares that rate (`output_rate_hz`),
and the FM demodulator and stereo decoder follow it, computing their
coefficients for 336 kHz. The FM demodulator normalizes the phase change to
±75 kHz.
The [stereo multiplex decoder](https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.450-4-201910-I%21%21PDF-E.pdf)
recovers the 38 kHz difference channel from the 19 kHz pilot, blends to mono
when the pilot fades, and applies 50 µs de-emphasis. Matching anti-alias
resamplers feed the left and right channels to a 48 kHz audio sink.

Both LAN radios report 671,999 samples/s when asked for 672 kS/s. S7 accepts
the realized rate and reports it
([ADR-028](../../../doc/S7_Architectural_Decisions.md#adr-028)). The graph and
audio device use nominal rates. The 32,768-frame playback queue absorbs short-term
jitter. If it empties, the sink plays silence while the queue refills, then
resumes playback. A device disconnection or loss of SDR stream continuity
still ends the run with an error.

## Live check of the offset tuning (2026-11-29)

`tools/check_fm_receiver_live.py --s7hw build-release/s7hw --output <dir>`
receives only and plays nothing. It runs a recording variant of this
diagram twice for 4 s: offset tuning as saved, and tuned onto the station
with no shift. For each it reports the 19 kHz pilot against the 16–18 kHz
guard band of the demodulated multiplex. `--device` selects another radio.

On 2026-11-29, with the LibreSDR at `ip:analog.local`:

- **The capture was clean:** `s7hw` delivered every frame (2 688 000 per
  run, no native errors) with the FrequencyShifter in the graph.
- **The tuning arithmetic is right:** a 1 s raw I/Q capture at the offset
  tuning showed the station's energy around −150 kHz. The receiver's DC
  offset appeared at 0 Hz, about 22 dB above the noise floor, now outside
  the station's band.
- **The station was weak that day:** only about 7 dB above the noise floor
  in 25 kHz bins, below FM's capture threshold. The demodulated multiplex
  was noise-dominated in both tunings (multiplex RMS about 1.1; pilot 0.0032
  offset, 0.0079 on-station), so the audio and pilot comparison is
  inconclusive.
- **A first attempt was invalid:** it used a −150 kHz shift, the wrong
  sign, which moved the station to −300 kHz. The SoapySDR smoke test's mock
  radio now models a station at a fixed RF frequency and fails with that
  sign.
- **The second radio failed:** `ip:analog1.local` delivered a degenerate
  stream.

The audio-quality comparison, with a better antenna or a stronger station,
is planned for 0.3.0 (maintainer, 2026-11-29). `s7radio_channel_select_smoke` verifies the channel selection
offline.

