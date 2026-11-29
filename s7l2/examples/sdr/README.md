# SDR examples

- [Live stereo FM receiver](fm_receiver.s7diagram) tunes 88.7 MHz with SoapySDR
  and plays 48 kHz stereo audio. See the [tuning and playback guide](FM_RECEIVER.md).
- [Live SDR spectrum](live_spectrum.s7diagram) shows the I/Q spectrum around
  88.9 MHz in the Live spectrum viewer; see the [guide](LIVE_SPECTRUM.md).
- [Offline FM channel selection](fm_channel_select.s7diagram) needs no radio.
  A 672 kS/s capture holds station A at −150 kHz (1 kHz tone) and station B
  at +150 kHz (1.7 kHz tone).
  - **Selection:** a `FrequencyShifter` (+150 kHz) brings A to 0 Hz; a
    `Resampler` declaring 336 kHz (`output_rate_hz`) filters B out while
    decimating; `FmDemodulator` recovers the tone.
  - **To run:** 1 s at 672,000 Hz.
  - **What to see:** Live spectrum shows both stations, and Recovered audio
    is a 1 kHz sine of amplitude 0.5. Set `select` → `shift_hz` to −150000
    to hear station B instead.
  - **Check:** `s7radio_channel_select_smoke` runs the same graph headlessly
    and checks the tone and the rejection of station B.
- [Basic SoapySDR capture](sdr_receive.json) checks the receive path and
  reports frame counts. Replace the device selector before running it.
  C32 explicitly requests driver conversion.

Open diagrams in Studio and use `s7hw --check` to validate them without
activating a device. Capture requires a build with SoapySDR and a driver
that supports your radio.
