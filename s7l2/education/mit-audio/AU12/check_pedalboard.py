# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare every pedalboard sample against a separate PCM-domain model."""
import argparse
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
sys.path.insert(0, str(LAB.parent))
from duplex_reference import compare_duplex, device_diagram

RATE = 48000
COUNT = 4800
# Drive, tone, echo, master wet fractions and pre-clip gain.
SAVED = (1, 1, 1, 1, 3)
PROFILES = {
    "bypass": (1, 1, 1, 0, 3), "drive": (1, 0, 0, 1, 3),
    "tone": (0, 1, 0, 1, 3), "echo": (0, 0, 1, 1, 3), "combined": SAVED,
    "blend": (.25, .5, .75, .375, 4), "clamped": (-2, 2, 2, 2, 1e300),
    "hot": (1, 1, 1, 1, 1e300), "subnormal": (1, 1, 1, 1, 1e-310),
    "moving": (1, 1, 1, 0, 3),
}


def fixture():
    x = [0] * COUNT
    x[0], x[768], x[1536] = 32767, 8192, -32768
    for n in range(2400, 3840):
        t = (n-2400)/RATE
        x[n] = round(14000*math.exp(-55*t) * (math.sin(math.tau*220*t) + .35*math.sin(math.tau*660*t)))
    return x


def expression(n):
    # A slow triangular pedal sweep across the two extremes plus an abrupt release.
    return max(0, 32767-abs(n%2400-1200)*32) if n < 4000 else 0


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) == (channels, 2, RATE, COUNT)
        return list(struct.iter_unpack("<"+"h"*channels, f.readframes(COUNT)))


def blend(a, b, fraction):
    w = min(1, max(0, fraction))
    return (1-w)*a + w*b


def reference(x, settings, moving):
    drive, tone, echo, master, gain = settings
    clipped = [blend(v, max(-16384, min(16384, gain*v)), drive) for v in x]
    filtered = [blend(v, .25*v + (.5*clipped[n-1] if n else 0)
                      + (.25*clipped[n-2] if n >= 2 else 0), tone) for n, v in enumerate(clipped)]
    wet = [blend(v, .75*v + (.25*filtered[n-480] if n >= 480 else 0), echo) for n, v in enumerate(filtered)]
    fraction = 0
    for n, (sample, effected) in enumerate(zip(x, wet)):
        target = master + (expression(n)/32768 if moving else 0)
        fraction += (min(1, max(0, target))-fraction)/64
        yield blend(sample, effected, fraction)


def check_output(path, name):
    x = fixture()
    pairs = read(path, 2)
    for n, ((left, right), expected) in enumerate(zip(pairs, reference(x, PROFILES[name], name == "moving"))):
        assert left == x[n] and abs(right-expected) <= .500001, (name, n, right, expected)
    if name == "bypass":
        assert all(left == right for left, right in pairs)
    if name in ("tone", "echo", "combined"):
        marker = [b for _, b in pairs[768:768+483]]
        peak = max(range(len(marker)), key=marker.__getitem__)
        assert peak == (0 if name == "echo" else 1)
        assert (marker[480:483] == [0, 0, 0]) == (name == "tone")
    return pairs


def check_nonfinite(command, work, saved):
    # Inject inf - inf at the floating-point drive input. PCM16 cannot encode NaN.
    schema = json.loads(json.dumps(saved))
    schema["elements"].extend([
        dict(id="large", type="Constant", params=dict(value=1e308)),
        dict(id="infinite", type="Gain", params=dict(factor=2)),
        dict(id="invalid", type="Adder", params=dict(weights=[1, -1])),
    ])
    for c in schema["connections"]:
        if c["to_element"] == "drive_gain":
            c["from_element"] = "invalid"
    for source, destination, port in [("large", "infinite", 0), ("infinite", "invalid", 0), ("infinite", "invalid", 1)]:
        schema["connections"].append(dict(from_element=source, from_port=0, to_element=destination, to_port=port))
    sink = next(e["params"] for e in schema["elements"] if e["id"] == "out_pcm")
    for policy in ("saturate", "fault"):
        sink["overflow"] = policy
        (work/"schema.json").write_text(json.dumps(schema))
        run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                             text=True, capture_output=True, timeout=45)
        if policy == "fault":
            assert run.returncode and "NaN has no integer value" in run.stderr, run.stderr
        else:
            assert run.returncode == 0, run.stderr
            assert read(work/"output.wav", 2) == [(v, 0) for v in fixture()]


def verify(command):
    duplex = []
    if "--duplex" in command:
        pos = command.index("--duplex")
        command, duplex = command[:pos], command[pos+1:]
    doc = json.loads((LAB/"pedalboard.s7diagram").read_text())
    s = doc["schema"]
    params = {e["id"]: e["params"] for e in s["elements"]}
    controls = ["drive_mix", "tone_mix", "echo_mix", "out_mix"]
    assert tuple(params[k]["value"] for k in controls) + (params["drive_gain"]["factor"],) == SAVED
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == COUNT/RATE
    capture = [(v, expression(n)) for n, v in enumerate(fixture())]
    assert read(LAB/"input.wav", 2) == capture
    assert params["expression_gain"]["factor"] == 0
    s["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        (work/"input.wav").write_bytes((LAB/"input.wav").read_bytes())
        check_nonfinite(command, work, s)
        for name, settings in PROFILES.items():
            for k, v in zip(controls, settings):
                params[k]["value"] = v
            params["drive_gain"]["factor"] = settings[-1]
            params["expression_gain"]["factor"] = int(name == "moving")
            (work/"schema.json").write_text(json.dumps(s))
            result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                                    capture_output=True, text=True, timeout=45)
            assert result.returncode == 0, result.stderr
            pairs = check_output(work/"output.wav", name)
            if duplex:
                print(name, flush=True)
                compare_duplex(work, doc, capture, pairs, duplex, RATE)
                if name in ("bypass", "drive", "tone", "echo", "combined"):
                    for period in (32, 128, 512):
                        model = device_diagram(doc, RATE, "fixture", "stereo-loop", period, 4*period)
                        (work/"device.s7diagram").write_text(json.dumps(model))
                        subprocess.run([*duplex, "--profile-render", "device.s7diagram", "capture.txt",
                                        "expected.txt"], cwd=work, check=True, timeout=45)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        check_output(Path(sys.argv[2]), sys.argv[3])
    elif sys.argv[1:2] == ["--device-diagram"]:
        parser = argparse.ArgumentParser(description="Write a finite pedalboard profile for the selected PortAudio device.")
        parser.add_argument("device")
        parser.add_argument("output", type=Path)
        parser.add_argument("--period", type=int, choices=(32, 64, 128, 256, 512), default=128)
        parser.add_argument("--profile", choices=("bypass", "drive", "tone", "echo", "combined", "moving"), default="bypass")
        args = parser.parse_args(sys.argv[2:])
        model = json.loads((LAB/"pedalboard.s7diagram").read_text())
        model = device_diagram(model, RATE, "portaudio", args.device, args.period, 4*args.period)
        params = {e["id"]: e["params"] for e in model["schema"]["elements"]}
        for k, v in zip(("drive_mix", "tone_mix", "echo_mix", "out_mix"), PROFILES[args.profile]):
            params[k]["value"] = v
        params["expression_gain"]["factor"] = int(args.profile == "moving")
        with args.output.open("x") as stream:
            json.dump(model, stream, indent=2)
            stream.write("\n")
    else:
        verify(sys.argv[1:])
