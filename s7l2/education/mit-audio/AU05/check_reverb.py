# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check both rendered channels by convolving explicit comb and all-pass impulse trains."""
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
COUNT = 9600
IMPULSE = {0: 16384}


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getframerate(), f.getnframes(), f.getnchannels(), f.getsampwidth()) == (RATE, COUNT, channels, 2)
        return list(struct.iter_unpack("<" + "h"*channels, f.readframes(COUNT)))


def write_input(path, pulses):
    with wave.open(str(path), "wb") as f:
        f.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<h", pulses.get(n, 0)) for n in range(COUNT)))


def reference(pulses, gain, initial):
    comb = [0.] * COUNT
    for delay, feedback in ((149, gain), (211, .625)):
        for start, amplitude in pulses.items():
            for k, index in enumerate(range(start+delay, COUNT, delay)):
                comb[index] += .5 * amplitude * feedback**k
    # The nonzero A delay history circulates at its own feedback gain.
    if initial:
        for n in range(COUNT):
            comb[n] += .5 * initial * 32768 * gain**(n//149)
    # (z^-53 - h)/(1 - h*z^-53) has direct tap -h and a geometric train.
    diffuse = [-.5*x for x in comb]
    for start, amplitude in enumerate(comb):
        if amplitude:
            for k, n in enumerate(range(start+53, COUNT, 53)):
                diffuse[n] += .75 * amplitude * .5**k
    return [(pulses.get(n, 0)*.25 + .75*l, pulses.get(n, 0)*.25 + .75*r)
            for n, (l, r) in enumerate(zip(diffuse, comb))]


def verify_output(path, pulses, gain, initial=0):
    actual = read(path, 2)
    expected = reference(pulses, gain, initial)
    for n, (pair, target) in enumerate(zip(actual, expected)):
        for sample, ideal in zip(pair, target):
            assert abs(sample-max(-32768, min(32767, ideal))) <= .500001, (n, pair, target)
    return actual


def compare_duplex(work, doc, pulses, pairs, command):
    # Replace only file boundaries in the exact graph just rendered.
    model = json.loads(json.dumps(doc))
    for e in model["schema"]["elements"]:
        if e["type"] in ("WavSource", "WavSink"):
            e["type"] = "AudioSource" if e["type"] == "WavSource" else "AudioSink"
            e["params"] = dict(type="I16", backend="fixture", device="stereo-loop", channels=["0","1"],
                               frame_rate=[RATE,1], block_frames=64, queue_frames=256)
    (work/"device.s7diagram").write_text(json.dumps(model))
    (work/"capture.txt").write_text("".join(f"{pulses.get(n, 0)} 0\n" for n in range(COUNT)))
    (work/"expected.txt").write_text("".join(f"{left} {right}\n" for left, right in pairs))
    subprocess.run([*command, "--compare-render", "device.s7diagram", "capture.txt", "expected.txt"],
                   cwd=work, check=True, timeout=45)


def main(command):
    duplex = []
    if "--duplex" in command:
        separator = command.index("--duplex")
        command, duplex = command[:separator], command[separator+1:]
    assert read(LAB/"impulse.wav", 1) == [(IMPULSE.get(n, 0),) for n in range(COUNT)]
    doc = json.loads((LAB/"reverb.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == COUNT/RATE
    schema = doc["schema"]
    schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert params["gain_a"]["factor"] == .75 and params["delay_a"]["initial_value"] == 0
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        for name, pulses, gain, initial in [
                ("saved", IMPULSE, .75, 0), ("shorter", IMPULSE, .25, 0),
                ("signed input", {0: -8192, 53: 4096, 360: -2048, 9270: 8192}, -.625, 0),
                ("initial history", {}, .75, .03125), ("unstable", IMPULSE, 1.125, 0)]:
            params["gain_a"]["factor"] = gain
            params["delay_a"]["initial_value"] = initial
            write_input(work/"impulse.wav", pulses)
            (work/"schema.json").write_text(json.dumps(schema))
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, capture_output=True, text=True, timeout=45)
            assert run.returncode == 0, run.stderr
            pairs = verify_output(work/"output.wav", pulses, gain, initial)
            if duplex and name in ("saved", "signed input"):
                compare_duplex(work, doc, pulses, pairs, duplex)
            rails = sum(v in (-32768,32767) for pair in pairs for v in pair)
            if name == "unstable":
                assert rails and pairs[COUNT//149*149][1] == 32767
            else:
                assert rails == 0
            if name in ("saved", "shorter"):
                assert pairs[0] == (4096,4096) and pairs[149] == (-3072,6144)
                ratio = pairs[298][1] / pairs[149][1]
                rt60 = -3*149/(RATE*math.log10(ratio))
                left, right = zip(*pairs[1:])
                energy_ratio = sum(v*v for v in left)/sum(v*v for v in right)
                assert abs(energy_ratio-1) < .001
                print(f"{name}: comb A RT60 {rt60*1000:.3f} ms, wet energy ratio {energy_ratio:.6f}")
            if name == "initial history":
                assert pairs[0] == (-192,384)
            if name == "unstable":
                print(f"unstable: {rails} clipped channel samples")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        verify_output(Path(sys.argv[2]), IMPULSE, float(sys.argv[3]))
    else:
        main(sys.argv[1:])
