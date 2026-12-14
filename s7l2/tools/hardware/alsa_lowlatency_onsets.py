#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Marker delays in an alsa_lowlatency_probe recording.

The probe plays a noise burst at every whole second; the delay of each burst
is the first captured sample above the threshold after that second. A delay
that changes by more than --tolerance frames is a step. Prints one JSON line;
exits 1 if the recording steps or loses a marker.
"""
import argparse
import array
import json
import sys


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("recording", help="interleaved stereo S16_LE capture from alsa_lowlatency_probe")
    parser.add_argument("--channel", type=int, choices=(0, 1), default=0, help="looped input channel")
    parser.add_argument("--threshold", type=int, default=600, help="onset level (default 600 of 32767)")
    parser.add_argument("--tolerance", type=int, default=4, help="frames of onset jitter that are not a step")
    args = parser.parse_args()
    samples = array.array("h")
    with open(args.recording, "rb") as f:
        samples.frombytes(f.read())
    if sys.byteorder != "little":
        samples.byteswap()
    channel = samples[args.channel::2]
    onsets = []
    for second in range(1, len(channel) // 48000):
        window = channel[second * 48000:second * 48000 + 8000]
        onsets.append(next((i for i, v in enumerate(window) if abs(v) > args.threshold), None))
    found = [o for o in onsets if o is not None]
    steps, previous = [], None
    for second, onset in enumerate(onsets, start=1):
        if onset is not None and previous is not None and abs(onset - previous) > args.tolerance:
            steps.append({"second": second, "from": previous, "to": onset})
        if onset is not None:
            previous = onset
    result = {"markers": len(onsets), "missing": len(onsets) - len(found),
              "onset_min": min(found) if found else None, "onset_max": max(found) if found else None,
              "steps": steps}
    print(json.dumps(result))
    return 1 if steps or result["missing"] or not onsets else 0


if __name__ == "__main__":
    sys.exit(main())
