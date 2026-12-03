# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify every mixer sample and recover the two complex amplitudes by correlation."""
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
RATE = 48000
COUNT = 768
CARRIER = 6144 + 4096j
SIDEBAND = 2048j


def phasor(hz, n):
    return cmath.rect(1, math.tau * ((hz * n) % RATE) / RATE)


def read_iq(path):
    with wave.open(str(path), "rb") as stream:
        assert (stream.getframerate(), stream.getnchannels(), stream.getsampwidth(), stream.getnframes()) == (RATE, 2, 2, COUNT)
        return [complex(i, q) for i, q in struct.iter_unpack("<hh", stream.readframes(COUNT))]


def check_output(path, shift):
    samples = read_iq(path)
    for n, sample in enumerate(samples):
        ideal = CARRIER * phasor(9000 + shift, n) + SIDEBAND * phasor(10500 + shift, n)
        # Quantization occurs before and after the unit-magnitude rotation.
        # Each complex rounding can contribute at most sqrt(0.5) codes.
        assert abs(sample - ideal) <= math.sqrt(2) + 1e-8, (n, sample, ideal)
    for freq, amplitude in ((9000 + shift, CARRIER), (10500 + shift, SIDEBAND)):
        coefficient = sum(z * phasor(-freq, n) for n, z in enumerate(samples)) / COUNT
        assert abs(coefficient - amplitude) < .5, (freq, coefficient, amplitude)
        print(f"{freq:+d} Hz: {coefficient.real:.3f} {coefficient.imag:+.3f}j PCM codes")
    if shift > 0:
        assert abs(sum(samples) / COUNT) < .5, "wrong-sign mixer left the carrier at DC"


def main(command):
    fixture = LAB / "two_tone.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "9aa059cf4ea5a77fc545237283048c1c1d31c111d2460857ed9a41945954f94d"
    for n, sample in enumerate(read_iq(fixture)):
        ideal = CARRIER * phasor(9000, n) + SIDEBAND * phasor(10500, n)
        assert sample == complex(round(ideal.real), round(ideal.imag)), n
    doc = json.loads((LAB / "heterodyne.s7diagram").read_text())
    assert doc["dt"] == 1 / RATE and doc["studio_run"]["runtime_seconds"] == COUNT / RATE
    schema = doc["schema"]
    lo = next(element for element in schema["elements"] if element["id"] == "lo")
    assert lo["params"]["shift_hz"] == -9000
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": COUNT}
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(fixture, work)
        for shift in (-9000, 9000):
            lo["params"]["shift_hz"] = shift
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            check_output(work / "output.wav", shift)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_output(Path(sys.argv[2]), int(sys.argv[3]))
    else:
        main(sys.argv[1:])
