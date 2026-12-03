# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check AU07 gain reduction against a dB-domain compressor reference."""
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from wav_identity import check_output
from wav_noise_gate import FRAMES, LAB, RATE, tone


def check_compressor(path, ratio):
    envelope = 0.0
    expected = bytearray()
    for n in range(FRAMES):
        sample = tone(n)
        level = abs(sample) / 32768
        smoothing = 1 / 16 if level > envelope else 1 / 64
        envelope += smoothing * (level - envelope)
        above_db = max(0, 20 * math.log10(envelope / 0.125))
        gain_db = above_db / ratio - above_db
        pcm = round(sample * 10 ** (gain_db / 20))
        expected.extend(struct.pack("<hh", pcm, pcm))
    check_output(path, expected, 2)


def main(command):
    doc = json.loads((LAB / "compressor.s7diagram").read_text())
    assert doc["studio_run"]["runtime_seconds"] == FRAMES / RATE
    schema = doc["schema"]
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": FRAMES}
    gain = next(e for e in schema["elements"] if e["id"] == "gain")
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(LAB / "tone.wav", work)
        for ratio in (4, 2, 1):
            if ratio != 4:
                gain["params"]["exponent"] = 1 / ratio - 1
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            check_compressor(work / "output.wav", ratio)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_compressor(Path(sys.argv[2]), 1 / (1 + float(sys.argv[3])))
    else:
        main(sys.argv[1:])
