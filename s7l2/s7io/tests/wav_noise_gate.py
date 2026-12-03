# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the saved AU07 gate to its analytical threshold crossings."""
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from wav_identity import check_output

LAB = Path(__file__).resolve().parents[2] / "education/mit-audio/AU07"
FRAMES = 1440
RATE = 48000


def tone(frame):
    amplitude = 16384 if 480 <= frame < 960 else 2048
    return amplitude if frame % 48 < 24 else -amplitude


def check_gate(path, release):
    # The first decay multiplication is at frame 960.
    first_closed = 959 + math.ceil(math.log(0.125 / 0.5) / math.log(release))
    expected = bytearray()
    for frame in range(FRAMES):
        sample = tone(frame) if 480 <= frame < first_closed else 0
        expected.extend(struct.pack("<hh", sample, sample))
    check_output(path, expected, 2)


def main(command):
    doc = json.loads((LAB / "noise_gate.s7diagram").read_text())
    assert doc["studio_run"]["runtime_seconds"] == FRAMES / RATE
    check_output(LAB / "tone.wav", b"".join(struct.pack("<h", tone(n)) for n in range(FRAMES)), 1)
    schema = doc["schema"]
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": FRAMES}
    release = next(e for e in schema["elements"] if e["id"] == "release")
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(LAB / "tone.wav", work)
        for edited in (False, True):
            if edited:
                release["params"]["factor"] = 0.995
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            check_gate(work / "output.wav", 0.995 if edited else 0.99)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_gate(Path(sys.argv[2]), float(sys.argv[3]))
    else:
        main(sys.argv[1:])
