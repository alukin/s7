# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the AU04 impulse response, including every silent sample."""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from wav_identity import check_output

LAB = Path(__file__).resolve().parents[2] / "education/mit-audio/AU04"
FRAMES = 1920
RATE = 48000


def check_echo(path, feedback, wet=1):
    expected = bytearray(FRAMES * 4)
    struct.pack_into("<hh", expected, 0, 16384, 16384)
    for repeat, frame in enumerate(range(480, FRAMES, 480)):
        sample = round(16384 * wet * feedback ** repeat)
        struct.pack_into("<hh", expected, frame * 4, sample, sample)
    check_output(path, expected, 2)


def main(command):
    doc = json.loads((LAB / "echo.s7diagram").read_text())
    schema = doc["schema"]
    assert doc["studio_run"]["runtime_seconds"] == FRAMES / RATE
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": FRAMES}
    elements = {e["id"]: e["params"] for e in schema["elements"]}
    check_output(LAB / "impulse.wav", struct.pack("<h", 16384) + bytes(2 * (FRAMES - 1)), 1)
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(LAB / "impulse.wav", work)
        for mode in ("saved", "no feedback", "dry only"):
            if mode == "no feedback":
                elements["feedback"]["factor"] = 0
            elif mode == "dry only":
                elements["feedback"]["factor"] = 0.5
                elements["output_mix"]["weights"] = [1, 0]
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            check_echo(work / "output.wav", 0 if mode == "no feedback" else 0.5,
                       0 if mode == "dry only" else 1)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_echo(Path(sys.argv[2]), float(sys.argv[3]))
    else:
        main(sys.argv[1:])
