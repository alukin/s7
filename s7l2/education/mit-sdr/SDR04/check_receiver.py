# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure receiver gain imbalance, DC, residual noise and clipped ADC codes."""
import cmath
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
N = 1024


def read_iq(path):
    with wave.open(str(path), "rb") as stream:
        assert (stream.getnframes(), stream.getframerate(), stream.getsampwidth(), stream.getnchannels()) == (N, 48000, 2, 2)
        return list(struct.iter_unpack("<hh", stream.readframes(N)))


def measure(path, gain):
    pairs = read_iq(path)
    fixture = LAB / "receiver.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "993ffc22f9f25bb66656f69e3c7f6e02aba6963d3718af7115494b3b103e2dc8"
    source = read_iq(fixture)
    expected = [(max(-32768, min(32767, gain * i + 1024)), q) for i, q in source]
    assert pairs == expected, "receiver output differs from signed ADC reference"
    clipped = sum(i in (-32768, 32767) for i, q in pairs)
    samples = [complex(i, q) for i, q in pairs]
    rotations = [cmath.exp(1j * math.tau * (n % 8) / 8) for n in range(N)]
    dc = sum(samples) / N
    tone = sum(z * r.conjugate() for z, r in zip(samples, rotations)) / N
    image = sum(z * r for z, r in zip(samples, rotations)) / N
    residual = sum(abs(z - dc - tone * r - image * r.conjugate()) ** 2
                   for z, r in zip(samples, rotations)) / N
    rejection = 20 * math.log10(abs(tone / image))
    residual_db = 10 * math.log10(residual / 32768**2)
    print(f"gain {gain}: DC {dc}, image rejection {rejection:.2f} dB, residual {residual_db:.2f} dBFS, clipped {clipped}")
    if gain == 2:
        assert clipped == 0 and abs(dc - 1024) < 2
        assert abs(rejection - 20 * math.log10(3)) < 0.02
        assert -65 < residual_db < -62
    else:
        assert gain == 8 and clipped == 768


def main(command):
    diagram = json.loads((LAB / "receiver.s7diagram").read_text())
    assert diagram["dt"] == 1 / 48000 and int(diagram["studio_run"]["runtime_seconds"] * 48000) == N
    schema = diagram["schema"]
    schema["simulation"] = {"sample_rate_hz": 48000, "frequency_hz": 48000, "periods": N}
    front = next(e for e in schema["elements"] if e["id"] == "gain")
    assert front["params"]["factor"] == 2
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(LAB / "receiver.wav", work)
        for gain in (2, 8):
            front["params"]["factor"] = gain
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            measure(work / "output.wav", gain)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        measure(Path(sys.argv[2]), int(sys.argv[3]))
    else:
        main(sys.argv[1:])
