# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the signed frequency and every PCM component in the SDR01 replay."""
import cmath
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

from wav_identity import check_output

LAB = Path(__file__).resolve().parents[2] / "education/mit-sdr/SDR01"
RATE = 48000
N = 768


def reference(n, q_sign):
    phase = 2 * math.pi * (n % 8) / 8
    iq = complex(round(8192 * math.cos(phase)), q_sign * round(8192 * math.sin(phase)))
    return iq * cmath.exp(2j * math.pi * (n % 16) / 16)


def check_rotation(path, q_sign):
    rotated = [reference(n, q_sign) for n in range(N)]
    pcm = b"".join(struct.pack("<hh", round(z.real), round(z.imag)) for z in rotated)
    check_output(path, pcm, 2)
    with wave.open(str(path), "rb") as wav:
        frame = [complex(i, q) for i, q in struct.iter_unpack("<hh", wav.readframes(256))]
    bins = [abs(sum(z * cmath.exp(-2j * math.pi * k * n / 256) for n, z in enumerate(frame)))
            for k in range(-128, 128)]
    peak = bins.index(max(bins)) - 128
    assert peak * RATE / 256 == 3000 + q_sign * 6000


def main(command):
    doc = json.loads((LAB / "iq_rotation.s7diagram").read_text())
    assert doc["studio_run"]["runtime_seconds"] * RATE == N
    schema = doc["schema"]
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": N}
    polarity = next(e for e in schema["elements"] if e["id"] == "q_sign")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        shutil.copy(LAB / "iq.wav", work)
        for sign in (1, -1):
            if sign < 0:
                polarity["params"]["factor"] = sign
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            check_rotation(work / "output.wav", sign)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_rotation(Path(sys.argv[2]), int(sys.argv[3]))
    else:
        main(sys.argv[1:])
