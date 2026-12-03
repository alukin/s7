# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Score absolute-position linear interpolation and the causal feedback recurrence."""
import json
import math
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
COUNT = 12000


def fixture():
    rng = random.Random(808)
    return [round(3800*math.sin(math.tau*440*n/RATE) + 1700*math.sin(math.tau*1200*n/RATE))
            + rng.randrange(-1200, 1201) for n in range(COUNT)]


def write(path, samples):
    with wave.open(str(path), "wb") as f:
        f.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<h", v) for v in samples))


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) == (channels, 2, RATE, COUNT)
        return list(struct.iter_unpack("<"+"h"*channels, f.readframes(COUNT)))


def interpolate(values, position):
    left = math.floor(position)
    fraction = position-left
    a = values[left] if left >= 0 else 0
    b = values[left+1] if fraction and left+1 >= 0 else 0
    return a*(1-fraction) + b*fraction


def check_output(path, samples, delay, feedback=.4, polarity=1):
    pairs = read(path, 2)
    drive = []
    wet = 0
    for n, (x, pair) in enumerate(zip(samples, pairs)):
        chorus_lag = 720 + 180*math.sin(math.tau*2*n/RATE)
        chorus = interpolate(samples, n-chorus_lag)
        drive.append(x + feedback*wet)
        wet = interpolate(drive, n-delay(n))
        for measured, target in zip(pair, ((x+chorus)*.5, (x+polarity*wet)*.5)):
            assert abs(measured-target) <= .50001, (n, pair, target)
    return pairs


def sweep(depth):
    return lambda n: 48 + depth*math.sin(math.tau*4*n/RATE)


def run_cases(command):
    duplex = []
    if "--duplex" in command:
        pos = command.index("--duplex")
        duplex, command = command[pos+1:], command[:pos]
        sys.path.insert(0, str(LAB.parent))
        from duplex_reference import compare_duplex
    source = fixture()
    assert [(v,) for v in source] == read(LAB/"input.wav", 1)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        for case in ("saved", "freeze", "inverted", "short notch", "long notch", "short null", "fractional impulse", "jump", "out of range"):
            doc = json.loads((LAB/"effects.s7diagram").read_text())
            assert doc["studio_run"]["runtime_seconds"] == COUNT/RATE and doc["dt"] == 1/RATE
            schema = doc["schema"]
            schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
            nodes = {e["id"]: e for e in schema["elements"]}
            lfo = nodes["flanger_lfo"]["params"]
            assert (lfo["amplitude"], lfo["offset"], lfo["frequency_hz"]) == (24, 48, 4)
            samples = source
            delay = sweep(24)
            gain, sign = .4, 1
            if case == "freeze":
                lfo["amplitude"] = 0
                delay = sweep(0)
            elif case == "inverted":
                sign = -1
            elif case in ("short notch", "long notch", "short null", "fractional impulse", "jump"):
                lag = 24 if case in ("short notch", "short null") else 72
                if case == "fractional impulse":
                    lag = 24.25
                lfo.update(amplitude=0, offset=lag)
                delay = lambda n: lag
                gain = 0
                # Period 144: 333 1/3 Hz cancels at delay 72 and survives delay 24.
                samples = [round(8000*math.sin(math.tau*(n%144)/144)) for n in range(COUNT)]
                if case == "short null":
                    samples = [round(8000*math.sin(math.tau*(n%48)/48)) for n in range(COUNT)]
                if case == "fractional impulse":
                    samples = [8192] + [0]*(COUNT-1)
                if case == "jump":
                    nodes["flanger_lfo"].update(type="StepGenerator", params=dict(
                        initial_value=24, final_value=72, start_time=.125, type="F64"))
                    delay = lambda n: 24 if n < COUNT//2 else 72
            elif case == "out of range":
                lfo["offset"] = 150
            nodes["feedback"]["params"]["factor"] = gain
            nodes["polarity"]["params"]["factor"] = sign
            write(work/"input.wav", samples)
            (work/"schema.json").write_text(json.dumps(schema))
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, capture_output=True, text=True, timeout=45)
            if case == "out of range":
                assert run.returncode and "FractionalDelay delay must be within" in run.stderr, run
                continue
            assert run.returncode == 0, run.stderr
            pairs = check_output(work/"output.wav", samples, delay, gain, sign)
            if case in ("short notch", "long notch"):
                peak = max(abs(right) for _,right in pairs[144:])
                if case == "short notch":
                    assert 6900 < peak < 6950
                else:
                    assert peak == 0
                print(case, "333 Hz peak", peak)
            if case == "short null":
                assert all(right == 0 for _,right in pairs[48:])
            if case == "fractional impulse":
                assert [(n, r) for n, (_, r) in enumerate(pairs) if r] == [(0, 4096), (24, 3072), (25, 1024)]
            if case == "jump":
                jump = abs(pairs[6000][1]-pairs[5999][1])
                assert jump > 3000 and all(right == 0 for _,right in pairs[6000:])
                print("abrupt delay change", jump, "PCM codes")
            if duplex and case in ("saved", "inverted"):
                compare_duplex(work, doc, samples, pairs, duplex, RATE)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        check_output(Path(sys.argv[2]), fixture(), sweep(float(sys.argv[3])))
    else:
        run_cases(sys.argv[1:])
