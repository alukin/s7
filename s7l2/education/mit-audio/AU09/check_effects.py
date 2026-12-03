# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify gain modulation, signed AM sidebands and the pitch of a modulated read head."""
import cmath
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
COUNT = 12000
TONE = 1000
AMPLITUDE = 8192
CENTER = 96


def fixture():
    return [round(AMPLITUDE * math.sin(math.tau*(n % 48)/48)) for n in range(COUNT)]


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getsampwidth(), f.getnchannels(), f.getframerate(), f.getnframes()) == (2, channels, RATE, COUNT)
        return list(struct.iter_unpack("<"+"h"*channels, f.readframes(COUNT)))


def coefficient(samples, hz):
    return 2/COUNT * sum(x * cmath.rect(1, -math.tau*hz*n/RATE) for n, x in enumerate(samples))


def check_output(path, samples, hz, half_depth=.375, excursion=48, phase=0):
    pairs = read(path, 2)
    for n, (left, right) in enumerate(pairs):
        oscillator = math.sin(math.tau*hz*n/RATE + phase)
        gain = 1 - half_depth + half_depth*oscillator
        position = n - CENTER - excursion*oscillator
        k = math.floor(position)
        frac = position-k
        older = samples[k] if k >= 0 else 0
        newer = samples[k+1] if k+1 >= 0 else 0
        assert abs(left-samples[n]*gain) <= .50001, (n, left, gain)
        assert abs(right-((1-frac)*older + frac*newer)) <= .50001, (n, right, position)
    left, right = zip(*pairs)
    carrier = coefficient(left, TONE)
    low, high = coefficient(left, TONE-hz), coefficient(left, TONE+hz)
    expected_side = .5 * AMPLITUDE * half_depth
    assert abs(carrier + 1j*AMPLITUDE*(1-half_depth)) < .4, carrier
    assert abs(low - cmath.rect(expected_side, -phase)) < .4, low
    assert abs(high + cmath.rect(expected_side, phase)) < .4, high

    # Rising zero crossings give one period per pair, independently of the tap oracle.
    crossings = []
    for n in range(2*CENTER, COUNT-1):
        if right[n] <= 0 < right[n+1]:
            crossings.append(n - right[n]/(right[n+1]-right[n]))
    assert len(crossings) > 220
    measured = []
    for a, b in zip(crossings, crossings[1:]):
        pitch = RATE/(b-a)
        angle = math.tau*hz*(a+b)/(2*RATE) + phase
        target = TONE*(1-excursion*math.tau*hz/RATE*math.cos(angle))
        assert abs(pitch-target) < .12, (a, pitch, target)
        measured.append(pitch)
    deviation = TONE*excursion*math.tau*hz/RATE
    assert abs(min(measured)-(TONE-deviation)) < .12
    assert abs(max(measured)-(TONE+deviation)) < .12
    if not half_depth:
        assert list(left) == samples
    if not excursion:
        assert list(right) == [0]*CENTER + samples[:-CENTER]
    print(f"{hz} Hz LFO, phase {phase:.3f}: sidebands {abs(low):.2f}, {abs(high):.2f} PCM; "
          f"pitch {min(measured):.3f} to {max(measured):.3f} Hz")
    return pairs


def main(command):
    duplex = []
    if "--duplex" in command:
        pos = command.index("--duplex")
        command, duplex = command[:pos], command[pos+1:]
        sys.path.insert(0, str(LAB.parent))
        from duplex_reference import compare_duplex
    samples = fixture()
    assert read(LAB/"input.wav", 1) == [(v,) for v in samples]
    doc = json.loads((LAB/"effects.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == COUNT/RATE
    schema = doc["schema"]
    schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert (params["lfo"]["frequency_hz"], params["lfo"]["phase"], params["depth"]["factor"],
            params["excursion"]["factor"], params["base"]["value"]) == (4, 0, .375, 48, CENTER)
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work/"input.wav").write_bytes((LAB/"input.wav").read_bytes())
        for name, hz, depth, excursion, phase in [
                ("saved", 4, .375, 48, 0), ("fast", 8, .375, 48, 0),
                ("phase", 4, .375, 48, -math.pi/2), ("shallow", 4, .125, 16, 0),
                ("steady gain", 4, 0, 48, 0), ("steady delay", 4, .375, 0, 0),
                ("both steady", 4, 0, 0, 0), ("invalid delay", 4, .375, 144, -math.pi/2)]:
            params["lfo"].update(frequency_hz=hz, phase=phase)
            params["depth"]["factor"] = depth
            params["excursion"]["factor"] = excursion
            (work/"schema.json").write_text(json.dumps(schema))
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, capture_output=True, text=True, timeout=45)
            if name == "invalid delay":
                assert run.returncode and "FractionalDelay delay must be within" in run.stderr, run
                continue
            assert run.returncode == 0, run.stderr
            pairs = check_output(work/"output.wav", samples, hz, depth, excursion, phase)
            if duplex and name in ("saved", "phase", "fast"):
                compare_duplex(work, doc, samples, pairs, duplex, RATE)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        check_output(Path(sys.argv[2]), fixture(), float(sys.argv[3]))
    else:
        main(sys.argv[1:])
