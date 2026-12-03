# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the closed-form FM phasor and recover signed phase differences by unwrapping."""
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
DEVIATION = 12000
OMEGA = math.tau / 64


def read_pcm(path):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getnframes(), wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) == (COUNT, RATE, 2, 2)
        return list(struct.iter_unpack("<hh", wav.readframes(COUNT)))


def check_recording(path):
    angles = []
    for n, pair in enumerate(read_pcm(path)):
        # Finite cosine sum gives phase without integrating a copy of the production NCO.
        cosine_sum = math.sin((n + 1) * OMEGA / 2) * math.cos(n * OMEGA / 2) / math.sin(OMEGA / 2)
        phase = math.tau * DEVIATION / RATE * ((n + 1) / 8 + .75 * cosine_sum)
        z = complex(*pair)
        assert abs(z - cmath.rect(24576, phase)) < .72, (n, z, phase)
        angles.append(cmath.phase(z))
    differences = [b - a for a, b in zip(angles, angles[1:])]
    wraps = sum(abs(d) > math.pi for d in differences)
    assert wraps > 0 and min(differences) < -math.pi and max(differences) > math.pi
    steps = [0.] + [math.remainder(d, math.tau) for d in differences]
    for n in range(1, COUNT):
        expected = math.tau * DEVIATION / RATE * (.125 + .75 * math.cos(OMEGA * n))
        assert abs(steps[n] - expected) < .00006
    print(f"{path.name}: {wraps} branch-cut crossings; signed frequency "
          f"{min(steps)*RATE/math.tau:.2f} to {max(steps)*RATE/math.tau:.2f} Hz")
    return steps


def check_output(path, steps, deviation):
    pairs = read_pcm(path)
    for n, (raw, filtered) in enumerate(pairs):
        deflection = (steps[n] + (2 * steps[n-1] if n >= 1 else 0) + (steps[n-2] if n >= 2 else 0)) / 4
        refs = (steps[n] / math.pi, deflection * RATE / (math.tau * deviation))
        for code, ref in zip((raw, filtered), refs):
            assert abs(code - ref * 32768) <= .5000001, (deviation, n, code, ref)
    # Skip the first message period, then project onto the 750 Hz tone.
    amplitude = 2 * abs(sum(q * cmath.exp(-1j * OMEGA * n) for n, (_, q) in enumerate(pairs) if n >= 64)) / (32768 * (COUNT - 64))
    expected = DEVIATION / deviation * .75 * math.cos(OMEGA / 2)**2
    assert abs(amplitude - expected) < .00002
    print(f"{deviation} Hz receiver calibration: {amplitude:.6f} filtered message amplitude")
    return [p[0] for p in pairs]


def schema(name):
    doc = json.loads((LAB / (name + ".s7diagram")).read_text())
    assert doc["dt"] == 1 / RATE and doc["studio_run"]["runtime_seconds"] == COUNT / RATE
    model = doc["schema"]
    model["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": COUNT}
    return model


def run(command, work, model, expected_error=None):
    (work / "schema.json").write_text(json.dumps(model))
    result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                            capture_output=True, text=True, timeout=45)
    if expected_error is None:
        assert result.returncode == 0, result.stdout + result.stderr
    else:
        assert result.returncode != 0 and expected_error in result.stdout + result.stderr, result.stdout + result.stderr


def main(command):
    fixture = LAB / "carrier.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "57ae36dd833ae376fc848c61e4948da9ee716bf12cc72db7f8dfd9b4a066bf76"
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        mod = schema("modulate")
        run(command, work, mod)
        rx = schema("detect")
        calibration = next(e for e in rx["elements"] if e["id"] == "rx")["params"]
        assert calibration["deviation_hz"] == DEVIATION
        for source in (fixture, work / "generated.wav"):
            steps = check_recording(source)
            shutil.copy(source, work / "carrier.wav")
            raw = []
            for deviation in (DEVIATION, 18000):
                calibration["deviation_hz"] = deviation
                run(command, work, rx)
                raw.append(check_output(work / "output.wav", steps, deviation))
            assert raw[0] == raw[1]
        # First increment exceeds half a turn. A finite capture must not be published.
        (work / "generated.wav").unlink()
        next(e for e in mod["elements"] if e["id"] == "msg")["params"]["amplitude"] = 2
        run(command, work, mod, "unambiguous phase step")
        assert not (work / "generated.wav").exists()


if __name__ == "__main__":
    main(sys.argv[1:])
