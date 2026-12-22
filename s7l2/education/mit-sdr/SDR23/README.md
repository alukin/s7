# SDR23 · Decode a recorded Mode S extended squitter

With the s7radio plugin available, open [the receiver](receive.s7diagram), open **Pulse and frame events** and run the 1 ms profile. The input is an original synthetic stereo I/Q recording at 2 MHz. The companion mono recording marks continuity at each sample. The lab uses the pulse timing and published DF17 example from the [MIT 6.S965 receiver assignment](https://rfsoc.mit.edu/6S965/F25/assignments/week08/rfsoc_03).

1. Follow I² + Q² to the power threshold of 0.0625 FS². The I/Q phase varies across samples. The binary pulse decision depends only on power. Each sample spans 0.5 µs. Find the four high samples at offsets 0, 2, 7 and 9 in the first 16-sample preamble, starting at sample 8.
2. Read the event at sample 23 and the first tentative byte at sample 39. From the next pair after the preamble onward, a high then low encodes one, a low then high encodes zero, and equal decisions invalidate a pair. Bits arrive most significant first. The upper five bits of the first octet identify the downlink format. The first frame begins with hexadecimal 8D (DF17).
3. Inspect **events.wav**. Its left PCM16 channel carries event codes and its right carries tentative octets (−1 between bytes). Collect octets from a preamble through its terminal event, including an octet emitted on the terminal sample. A DF17 frame qualifies only after 112 bits with zero remainder under the Mode S generator polynomial 0x1FFF409. The direct-remainder test is specific to DF17 here. Other formats have their own parity rules.
4. Change **Power threshold** to 1, save a copy, reopen it and run again. The recorded pulses are now below threshold. The event trace stays at zero.

| Event | Meaning |
| --- | --- |
| 1 | Preamble complete. Begin collecting tentative octets |
| 2 | Completed DF17 with valid parity |
| −1 | Invalid PPM pair. Discard tentative octets |
| −2 | DF17 parity failed |
| −3 | Another downlink format completed. DF 0–15 occupy 56 bits and DF 16–31 occupy 112 |
| −4 | Continuity lost during the frame. Discard tentative octets |
| 0 | No event this tick |

The default capture accepts frames on samples 247, 487 and 1719. The first two are back-to-back. The later cases include a single flipped payload bit with intact pulse timing, a 56-bit DF11 frame, an invalid pulse pair, a gap within a frame, a malformed preamble and an incomplete final burst. No terminal acceptance is emitted at end of input for a partial frame. Frame origins are sample indices in the recording.

The [verifier](check_frames.py) reconstructs the seeded I/Q recording and gap mask, computes parity independently by polynomial long division and checks every event and octet from the saved graph. It includes the published DF17 frame and an independent synthetic test payload. It also exercises a noise-only record and a 1 MHz rate conflict.

```sh
python3 check_frames.py /absolute/path/to/s7runtime --plugin-dir /absolute/path/to/s7/plugins
```

The bundled I/Q is generated offline with bounded additive noise and one sample per half-bit. Independent RF recordings and live antenna reception are scheduled for [0.5.0](../../../docs/RELEASE_0.5.0.md#physical-rf-qualification). The bundled fixture uses a fixed sampling phase. The diagram, fixtures and verifier use GPL-3.0-or-later. This guide uses CC-BY-4.0. Original S7 work by Oleksiy Lukin and S7 contributors.
