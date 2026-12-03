# SDR18 · Find the frame boundary

Detect a known preamble in a stream of recovered symbols and collect the following byte. Carrier phase and symbol timing are known for this experiment. Packet position, continuity and the presence of a genuine preamble must be determined at the receiver.

1. Copy the lab to a writable directory and start Studio there. Open [the acquisition graph](acquire.s7diagram) and run its saved 16 ms profile. The 48 ksymbol/s stereo I/Q fixture contains real-axis BPSK. Positive I represents one. A separate mono mask supplies a numeric one for each valid symbol and zero at known capture gaps. Both recordings share the same index.
2. Open **Frame acquisition**. The first preamble starts at zero-based index 42. The correlation reaches +13 and **start** pulses at 54, the last chip. The receiver collects indices 55–62, publishes byte 0xA5 at 62 and resumes searching at 63. Locate the two other complete packets at origins 399 and 547. Their payloads are 0x00 and 0xFF.
3. Change **Acquisition threshold** from 13 to 11. Save a copy, reopen and run. The damaged legitimate preamble at origin 103 and the decoy at 475 each score 11. Both now trigger. Four more background windows trigger at 16, 627, 656 and 693. Compare both runs before deciding what a peak tells you about the packet.
4. Inspect the gap at 203. The exact preamble starting at 188 was acquired, but its payload is interrupted. The receiver emits status −1 and resumes searching. A second gap at 284 invalidates the preamble starting at 279. The final acquisition at 751 ends the recording with four payload symbols still due.

**Framing contract.** The 13-chip Barker word is 1111100110101 in arrival order. The next eight bits are the payload, most significant bit first. There is no checksum in this teaching format. For each full valid window the signed correlation equals 13 minus twice its Hamming distance from the word. The receiver accepts scores at or above the threshold while idle and suppresses acquisitions while collecting a byte. A complete matching word can occur in random data.

| Stereo PCM recording | Left channel | Right channel |
| --- | --- | --- |
| correlation.wav | Signed correlation at this index, with missing chips contributing zero | One on the last chip of an accepted preamble |
| state.wav | +1 on payload completion, −1 on a gap that aborts a payload, zero otherwise | Payload symbols still due after this index |
| packet.wav | Most recently acquired preamble's start index, initially −1 | Decoded byte on the completion tick, otherwise zero |

All three outputs use raw signed 16-bit integer codes. Use the completion status to distinguish a valid zero byte. On an abort, the status index identifies the gap and the held origin identifies the discarded fragment. At EOF the final remaining count and origin identify an unfinished payload. A partial preamble never starts a packet. The verifier keeps replay batches short enough to represent every exported origin exactly.

**False-alarm check.** For independent equiprobable bits a specified 13-symbol window matches the word with probability 1/8192. Allowing one mismatch admits 14/8192 windows. Those probabilities describe individual valid windows. Overlapping windows and the receiver's busy interval affect counts across a continuous stream. The [verifier](check_frames.py) presents every possible word in isolation, checks every sliding score against a direct comparison, tests back-to-back frames and moves a gap through every chip and payload position.

```sh
python3 check_frames.py /path/to/s7runtime
```

The diagram, fixtures and verifier are original work by Oleksiy Lukin and S7 contributors under GPL-3.0-or-later. This guide uses CC-BY-4.0. The exercise relates digital channel errors and synchronization to the MIT 6.02 readings and the MIT 6.973 synchronization lectures. [MIT 6.02 readings](https://ocw.mit.edu/courses/6-02-introduction-to-eecs-ii-digital-communication-systems-fall-2012/pages/readings/) · [MIT 6.973 lecture index](https://ocw.mit.edu/courses/6-973-communication-system-design-spring-2006/pages/lecture-notes/).
