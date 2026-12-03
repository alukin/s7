# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify applied gain against each plateau's closed form and check both ADC channels."""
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
COUNT = 1440
PLATEAUS = [(480, .0625), (480, .75), (128, 0.), (352, .0625)]
PHASES = (1, 1j, -1, -1j)


def read_codes(path, channels):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getnframes(), wav.getsampwidth(), wav.getnchannels(), wav.getframerate()) == (COUNT, 2, channels, RATE)
        return list(struct.iter_unpack("<" + "h" * channels, wav.readframes(COUNT)))


def reference(target):
    start = 1.
    for length, amplitude in PLATEAUS:
        def gain(k):
            if amplitude == 0:
                return min(8., start + k * target / 4)
            equilibrium = target / amplitude
            return equilibrium + (start - equilibrium) * (1 - amplitude / 4)**k

        for k in range(length):
            yield amplitude, gain(k)
        start = gain(length)


def quantize(x):
    # Mid-tread four-bit ADC, indices -8 through +7. Each code in the
    # four-bit model occupies 4096 counts in the exported PCM16 container.
    return max(-8, min(7, math.floor(8 * x + .5))) * 4096


def verify(work, target):
    output = read_codes(work / "output.wav", 2)
    gain_trace = read_codes(work / "gain.wav", 1)
    signal_power = error_power = 0.
    overloaded = []
    for n, (amplitude, gain) in enumerate(reference(target)):
        assert abs(gain_trace[n][0] - 2048 * gain) <= .50000001, (n, gain_trace[n], gain)
        ideal = gain * amplitude * PHASES[n % 4]
        expected = (quantize(ideal.real), quantize(ideal.imag))
        assert output[n] == expected, (n, output[n], expected)
        if any(math.floor(8 * v + .5) not in range(-8, 8) for v in (ideal.real, ideal.imag)):
            overloaded.append(n)
        if 800 <= n < 960:
            signal_power += abs(ideal)**2
            error_power += abs(complex(*output[n]) / 32768 - ideal)**2
    assert overloaded == list(range(480, 491 if target == .46 else 489)), overloaded
    sqnr = 10 * math.log10(signal_power / error_power)
    steady_code = quantize(target) / 32768
    assert abs(sqnr - 20 * math.log10(target / abs(target - steady_code))) < .001
    print(f"target {target}: {len(overloaded)} overloaded samples, last at {overloaded[-1]}, settled SQNR {sqnr:.3f} dB")


def run(command, work, schema):
    (work / "schema.json").write_text(json.dumps(schema))
    subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work, check=True, timeout=45)


def main(command):
    fixture = LAB / "levels.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "fd7d6b2125c7e03815cab3f377d5658c103382d470bba9222c8759911289ce6d"
    for n, (pair, (amplitude, _)) in enumerate(zip(read_codes(fixture, 2), reference(.46))):
        assert complex(*pair) == 32768 * amplitude * PHASES[n % 4]
    doc = json.loads((LAB / "gain_control.s7diagram").read_text())
    assert doc["dt"] == 1 / RATE and doc["studio_run"]["runtime_seconds"] == COUNT / RATE
    schema = doc["schema"]
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert params["target"]["value"] == .46
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": COUNT}
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(fixture, work)
        for target in (.46, .32):
            params["target"]["value"] = target
            run(command, work, schema)
            verify(work, target)

        # Freeze gain at unity and probe immediately on both sides of every
        # representable transition, including negative and positive ties.
        params["update"]["weights"] = [1, 0]
        codes = [k * 4096 + 2048 + d for k in range(-8, 7) for d in (-1, 0, 1)]
        codes += [-32768, 32767]
        pairs = [(codes[n % len(codes)], codes[-1 - n % len(codes)]) for n in range(COUNT)]
        with wave.open(str(work / "levels.wav"), "wb") as wav:
            wav.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
            wav.writeframes(b"".join(struct.pack("<hh", *p) for p in pairs))
        run(command, work, schema)
        assert all(pair == (2048,) for pair in read_codes(work / "gain.wav", 1))
        for pair, out in zip(pairs, read_codes(work / "output.wav", 2)):
            assert out == tuple(quantize(x / 32768) for x in pair), (pair, out)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        verify(Path(sys.argv[2]), float(sys.argv[3]))
    else:
        main(sys.argv[1:])
