# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the saved transmitter, coherent projection and Euclidean slicer."""
import json
import math
from pathlib import Path
import random
import shutil
import statistics
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
LEVELS = (-3, -1, 1, 3)
WORD = (-1, 1, 1, -1, 1, -1, -1, 1, -3, -1, 3, 1, -1, -3, 1, 3)
GRAY = (0, 1, 3, 2)
CARRIER = (1, 1j, -1, -1j) * 2
UNIT = 2048


def read(path, channels, rate):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getframerate(), f.getsampwidth()) == (channels, rate, 2)
        return list(struct.iter_unpack("<" + "h"*channels, f.readframes(f.getnframes())))


def run(command, work, name, count, phase=0):
    document = json.loads((LAB / (name + ".s7diagram")).read_text())
    assert document["dt"] == 1/48000 and document["studio_run"]["runtime_seconds"] == .016
    model = document["schema"]
    params = {n["id"]: n["params"] for n in model["elements"]}
    if name == "detect":
        assert params["lo"]["phase"] == 0
        params["lo"]["phase"] = phase
    params["out"]["frame_count"] = count
    model["simulation"] = dict(sample_rate_hz=48000, frequency_hz=48000, periods=count)
    (work/"schema.json").write_text(json.dumps(model))
    result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                            cwd=work, capture_output=True, text=True, timeout=45)
    assert result.returncode == 0, result.stdout + result.stderr


def receive(command, work, rows, phase=0):
    run(command, work, "detect", len(rows), phase)
    output = read(work/"output.wav", 2, 48000)
    assert len(output) == len(rows)
    indices = []
    for i in range(0, len(rows), 8):
        vector = sum(complex(*s)*c.conjugate() for s, c in zip(rows[i:i+8], CARRIER))/8
        projected = vector.real*math.cos(phase) - vector.imag*math.sin(phase)
        score, index = output[i+7]
        assert abs(score - projected) <= .501, (score, projected)
        distances = [abs(projected - UNIT*level) for level in LEVELS]
        # At a midpoint both adjacent levels minimize Euclidean distance.
        assert 0 <= index < 4 and distances[index] <= min(distances) + 1e-8, (score, index)
        indices.append(index)
    return indices


def expected_ber(levels, sigma):
    normal = statistics.NormalDist()
    bits = int(math.log2(len(levels)))
    edges = [-math.inf, *((a+b)*UNIT/2 for a,b in zip(levels, levels[1:])), math.inf]
    labels = GRAY if bits == 2 else (0, 1)
    total = 0
    for x, label in zip(levels, labels):
        cdf = [normal.cdf((t-x*UNIT)/sigma) for t in edges]
        total += sum((label ^ other).bit_count()*(b-a)
                     for other,a,b in zip(labels, cdf, cdf[1:]))
    return total / (len(levels)*bits)


def noisy(command, work, levels, db):
    bits = int(math.log2(len(levels)))
    energy = 8*UNIT**2 * statistics.mean(x*x for x in levels)
    sigma = math.sqrt(energy / (2*bits*10**(db/10)))
    costs = []
    for seed in range(8):
        data = random.Random(1200+seed)
        noise = random.Random(12000+100*db+seed)
        sent = data.choices(levels, k=2048)
        rows = [(round(x*UNIT*c.real + noise.gauss(0, sigma)),
                 round(x*UNIT*c.imag + noise.gauss(0, sigma))) for x in sent for c in CARRIER]
        with wave.open(str(work/"carrier.wav"), "wb") as f:
            f.setparams((2, 2, 48000, 0, "NONE", "not compressed"))
            f.writeframes(b"".join(struct.pack("<hh", *r) for r in rows))
        for x, idx in zip(sent, receive(command, work, rows)):
            cost = (GRAY[LEVELS.index(x)] ^ GRAY[idx]).bit_count() if bits == 2 else int((x > 0) != (idx >= 2))
            costs.append(cost/bits)
    # Symbol observations are independent. The two Gray bits within a symbol can be correlated.
    measured = statistics.mean(costs)
    radius = 3.291*statistics.stdev(costs)/math.sqrt(len(costs))
    theory = expected_ber(levels, sigma/math.sqrt(8))
    print(f"{len(levels)}-PAM {db} dB: BER {measured:.6f} ± {radius:.6f}, theory {theory:.6f}")
    assert abs(measured-theory) <= radius


def main(command):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        payload = WORD*6
        assert read(LAB/"symbols.wav", 1, 6000) == [(v,) for v in payload]
        shutil.copy(LAB/"symbols.wav", work)
        run(command, work, "modulate", len(payload)*8)
        rows = read(work/"generated.wav", 2, 48000)
        assert rows == read(LAB/"carrier.wav", 2, 48000)
        assert rows == [(int(x*UNIT*c.real), int(x*UNIT*c.imag)) for x in payload for c in CARRIER]
        shutil.copy(work/"generated.wav", work/"carrier.wav")
        for sign, phase in ((1, 0), (-1, math.pi)):
            assert receive(command, work, rows, phase) == [LEVELS.index(sign*x) for x in payload]
        for levels in ((-1, 1), LEVELS):
            for db in (2, 4, 6):
                noisy(command, work, levels, db)


if __name__ == "__main__":
    main(sys.argv[1:])
