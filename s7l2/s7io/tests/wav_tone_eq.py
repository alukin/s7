# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare AU03's PCM output with a direct-form difference equation per band."""
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from wav_identity import check_output

LAB = Path(__file__).resolve().parents[2] / "education/mit-audio/AU03"
RATE = 48000


def band(samples, frequency, gain_db, kind):
    # Allpass numerator is the reversed denominator. Combine the dry and
    # allpass polynomials before evaluating the section, independently of S7.
    omega = 2 * math.pi * frequency / RATE
    if kind == "peak":
        alpha = math.sin(omega) / 2  # Q = 1
        den = [1 + alpha, -2 * math.cos(omega), 1 - alpha]
    else:
        tangent = math.tan(omega / 2)
        den = [1 + tangent, tangent - 1]
    gain = 10 ** (gain_db / 20)
    mix = (gain - 1) / 2 if kind == "low" else (1 - gain) / 2
    num = [(1 + gain) / 2 * a + mix * b for a, b in zip(den, reversed(den))]
    output = []
    for n in range(len(samples)):
        feed = sum(c * samples[n-i] for i, c in enumerate(num) if i <= n)
        feedback = sum(c * output[n-i] for i, c in enumerate(den[1:], 1) if i <= n)
        output.append((feed - feedback) / den[0])
    return output


def reference_pcm(mid_db):
    samples = [0] * 1024
    samples[0], samples[511] = 16384, -8192
    check_output(LAB / "impulse.wav", struct.pack("<1024h", *samples), 1)
    for frequency, db, kind in [(100, 6, "low"), (1600, mid_db, "peak"), (12000, 3, "high")]:
        samples = band(samples, frequency, db, kind)
    return b"".join(struct.pack("<hh", round(x / 4), round(x / 4)) for x in samples)


def main(command):
    doc = json.loads((LAB / "tone_eq.s7diagram").read_text())
    assert math.floor(doc["studio_run"]["runtime_seconds"] * RATE) == 1024
    schema = doc["schema"]
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": 1024}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        shutil.copyfile(LAB / "impulse.wav", work / "impulse.wav")
        (work / "schema.json").write_text(json.dumps(schema))
        subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                       cwd=work, check=True, timeout=45)
        check_output(work / "output.wav", reference_pcm(-9), 2)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_output(Path(sys.argv[2]), reference_pcm(float(sys.argv[3])), 2)
    else:
        main(sys.argv[1:])
