# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure three AM lines and check the two causal detectors, including startup."""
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
COUNT = 768
RATE = 48000


def read_pairs(path):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getframerate(), wav.getnframes(), wav.getnchannels(), wav.getsampwidth()) == (RATE, COUNT, 2, 2)
        return list(struct.iter_unpack("<hh", wav.readframes(COUNT)))


def tone(n, frequency):
    return cmath.rect(1, math.tau * (n * frequency % RATE) / RATE)


def verify_carrier(path):
    iq = [complex(i, q) / 32768 for i, q in read_pairs(path)]
    for n, value in enumerate(iq):
        ideal = (2 / 3 + .25 * math.cos(math.tau * n / 64)) * tone(n, 6000)
        assert abs(value - ideal) < .72 / 32768, (n, value, ideal)
    for hz, expected in ((5250, .125), (6000, 2 / 3), (6750, .125)):
        coefficient = sum(z * tone(n, -hz) for n, z in enumerate(iq)) / COUNT
        assert abs(coefficient - expected) < .00001, (hz, coefficient)
    return iq


def verify_detectors(work, phase, iq):
    samples = read_pairs(work / "output.wav")
    for n, pair in enumerate(samples):
        window = range(max(0, n - 7), n + 1)
        envelope = sum(abs(iq[k]) for k in window) / 8
        coherent = sum((iq[k] * tone(k, -6000) * cmath.rect(1, phase)).real for k in window) / 8
        for observed, reference in zip(pair, (envelope, coherent)):
            assert abs(observed - 32768 * reference) <= .5000001, (phase, n, observed, reference)
    # Use only complete 750 Hz cycles after the filter fills.
    def line(channel):
        return 2 * abs(sum(samples[n][channel] / 32768 * tone(n, -750) for n in range(64, COUNT))) / (COUNT - 64)
    expected = .25 * math.sin(math.pi * 8 / 64) / (8 * math.sin(math.pi / 64))
    env, coh = line(0), line(1)
    assert abs(env - expected) < .00002 and abs(coh - expected * abs(math.cos(phase))) < .00002
    print(f"phase {math.degrees(phase):g} degrees: settled 750 Hz amplitude {env:.6f} FS envelope, {coh:.6f} FS coherent")


def schema(name):
    doc = json.loads((LAB / (name + ".s7diagram")).read_text())
    assert doc["dt"] == 1 / RATE and doc["studio_run"]["runtime_seconds"] == COUNT / RATE
    model = doc["schema"]
    model["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": COUNT}
    return model


def run(command, model, work):
    (work / "schema.json").write_text(json.dumps(model))
    subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work, check=True, timeout=45)


def main(command):
    fixture = LAB / "carrier.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "7896ea5ecdd0486fd706987569b6efcbee40ce4dc4d33b6b08bd0a914d3efe11"
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        run(command, schema("modulate"), work)
        receiver = schema("detect")
        lo = next(e for e in receiver["elements"] if e["id"] == "lo")
        assert lo["params"]["phase"] == 0
        for source in (fixture, work / "generated.wav"):
            iq = verify_carrier(source)
            shutil.copy(source, work / "carrier.wav")
            for angle in (0., math.pi / 3, math.pi / 2):
                lo["params"]["phase"] = angle
                run(command, receiver, work)
                verify_detectors(work, angle, iq)


if __name__ == "__main__":
    main(sys.argv[1:])
