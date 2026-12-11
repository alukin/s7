# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the network peer's mono return with AU03's direct-form reference."""
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "s7io/tests"))
from wav_tone_eq import reference_pcm

expected = [left for left, right in struct.iter_unpack("<hh", reference_pcm(-9))][:513]


def verify(diagram, latency, options):
    result = subprocess.run([*sys.argv[1:-1], str(diagram), *options], check=True, stdout=subprocess.PIPE, text=True)
    received = [int(line) for line in result.stdout.splitlines()]
    delayed = [0] * latency + expected
    assert len(received) == len(delayed), (diagram, options, len(received), len(delayed))
    for frame, (actual, reference) in enumerate(zip(received, delayed)):
        assert actual == reference, (diagram, options, frame, actual, reference)


buffered = Path(sys.argv[-1]).with_name("buffered_audio_loop.s7diagram")
for diagram, latency in ((Path(sys.argv[-1]), 0), (buffered, 256)):
    for options in ([], ["--stall-return"], ["--stall-uplink"], ["--batch"], ["--stall-return", "--batch"], ["--stall-uplink", "--batch"]):
        verify(diagram, latency, options)

# The physical LAN profile also preserves every sample across its longer startup delay.
verify(buffered.with_name("lan_audio_loop.s7diagram"), 12288, ["--batch"])

# Neither direction divides the 64-frame capture block. Filter history must
# survive packet boundaries and short tails in both packet-size orderings.
with TemporaryDirectory() as directory:
    fixture = json.loads(buffered.read_text())
    for uplink, downlink in ((37, 13), (13, 37)):
        for element in fixture["schema"]["elements"]:
            if element["type"] in ("NetFrameSink", "NetFrameSource"):
                element["params"]["max_frames_per_packet"] = uplink if element["id"].startswith("uplink_") else downlink
                element["params"]["window_packets"] = 64
        diagram = Path(directory) / f"loop-{uplink}-{downlink}.s7diagram"
        diagram.write_text(json.dumps(fixture))
        verify(diagram, 256, ["--batch"])
