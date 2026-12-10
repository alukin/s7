# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the network peer's mono return with AU03's direct-form reference."""
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "s7io/tests"))
from wav_tone_eq import reference_pcm

expected = [left for left, right in struct.iter_unpack("<hh", reference_pcm(-9))][:513]
for diagram, latency in ((Path(sys.argv[-1]), 0), (Path(sys.argv[-1]).with_name("buffered_audio_loop.s7diagram"), 256)):
    delayed = [0] * latency + expected
    for options in ([], ["--stall-return"], ["--stall-uplink"], ["--batch"], ["--stall-return", "--batch"], ["--stall-uplink", "--batch"]):
        result = subprocess.run([*sys.argv[1:-1], str(diagram), *options], check=True, stdout=subprocess.PIPE, text=True)
        received = [int(line) for line in result.stdout.splitlines()]
        assert len(received) == len(delayed), (diagram, options, len(received), len(delayed))
        for frame, (actual, reference) in enumerate(zip(received, delayed)):
            assert actual == reference, (diagram, options, frame, actual, reference)
