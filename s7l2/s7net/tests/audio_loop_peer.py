# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the network peer's mono return with AU03's direct-form reference."""
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "s7io/tests"))
from wav_tone_eq import reference_pcm

result = subprocess.run(sys.argv[1:], check=True, stdout=subprocess.PIPE, text=True)
received = [int(line) for line in result.stdout.splitlines()]
expected = [left for left, right in struct.iter_unpack("<hh", reference_pcm(-9))][:513]
assert len(received) == len(expected), (len(received), len(expected))
for frame, (actual, reference) in enumerate(zip(received, expected)):
    assert actual == reference, (frame, actual, reference)

subprocess.run([*sys.argv[1:], "--stall-return"], check=True)
subprocess.run([*sys.argv[1:], "--stall-uplink"], check=True)
