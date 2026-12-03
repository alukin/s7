# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check overlap-save alignment, normalization and the full linear filter tail."""
import cmath
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
COUNT = 960
TAPS = [.5, 0, 0, 0, .5]


def fixture():
    x = [0] * COUNT
    x[7], x[8] = 14000, -8000
    for start, end, period in [(96, 416, 32), (480, 800, 8)]:
        for n in range(start, end):
            x[n] = round(8192 * math.sin(math.tau * (n % period) / period))
    x[925] = -12000
    return x


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) == (channels, 2, RATE, COUNT)
        return list(struct.iter_unpack("<" + "h" * channels, f.readframes(COUNT)))


def dft(values, inverse=False):
    size = len(values)
    sign = 1 if inverse else -1
    return [sum(v * cmath.exp(sign * 1j * math.tau * k * n / size)
                for n, v in enumerate(values)) / (size if inverse else 1) for k in range(size)]


def check(path, block, size, taps):
    x = fixture()
    direct = [sum(t * x[n-k] for k, t in enumerate(taps) if n >= k) for n in range(COUNT)]
    pairs = read(path, 2)
    for n, (left, right) in enumerate(pairs):
        expected = direct[n-block+1] if n >= block-1 else 0
        assert abs(left-direct[n]) <= .50001 and abs(right-expected) <= .50001, (n, left, right, expected)
    # Assemble overlapping DFT frames independently at the adjacent signed markers.
    response = dft(taps + [0] * (size-len(taps)))
    for end in range(block, 33, block):
        signal = dft([x[n] if n >= 0 else 0 for n in range(end-size, end)])
        valid = dft([a*b for a, b in zip(response, signal)], inverse=True)[-block:]
        assert max(abs(v-actual) for v, actual in zip(valid, direct[end-block:end])) < 1e-7
    assert pairs[925+len(taps)-1+block-1][1] == round(-12000*taps[-1])
    if taps == TAPS:
        assert max(abs(r) for _, r in pairs[520:790]) == 0
        assert max(abs(r) for _, r in pairs[160:400]) > 7400
        # A circular convolution of disjoint eight-sample blocks loses the prior marker at index 11.
        wrapped = sum(t*x[8+(3-k)%8] for k, t in enumerate(taps))
        assert abs(wrapped-direct[11]) == 7000


def main(command):
    plugin = os.environ.get("S7_EDUCATION_SPECTRAL_PLUGIN")
    if plugin:
        if not Path(plugin).is_file():
            print("AU11 requires the optional s7spectral SDK plugin")
            return 77
        command += ["--plugin-dir", str(Path(plugin).parent)]
    doc = json.loads((LAB/"convolve.s7diagram").read_text())
    assert doc["studio_run"]["runtime_seconds"] == COUNT/RATE and doc["dt"] == 1/RATE
    schema = doc["schema"]
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert params["fft"] == dict(taps=TAPS, fft_size=16, block_size=8)
    assert read(LAB/"input.wav", 1) == [(v,) for v in fixture()]
    schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work/"input.wav").write_bytes((LAB/"input.wav").read_bytes())
        for size, block, taps in [(16, 8, TAPS), (16, 4, TAPS), (8, 1, TAPS),
                                  (16, 7, [.25, -.125, 0, .25, 0, 0, .125, -.25, .125]), (8, 8, TAPS)]:
            params["fft"].update(fft_size=size, block_size=block, taps=taps)
            params["direct"]["taps"] = taps
            (work/"schema.json").write_text(json.dumps(schema))
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, text=True, capture_output=True, timeout=45)
            if size < block+len(taps)-1:
                assert run.returncode and "fft_size >= block_size" in run.stderr, run.stderr
            else:
                assert run.returncode == 0, run.stderr
                check(work/"output.wav", block, size, taps)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
