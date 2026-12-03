# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check integer decimation against direct FIR convolution and four polyphase sums."""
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
INPUT_RATE = 48000
OUTPUT_RATE = 12000
FACTOR = INPUT_RATE // OUTPUT_RATE
COUNT = 3072


def phasor(hz, n, rate):
    return cmath.rect(1, math.tau * ((hz * n) % rate) / rate)


def read_iq(path, rate, count):
    with wave.open(str(path), "rb") as stream:
        assert (stream.getframerate(), stream.getnchannels(), stream.getsampwidth(), stream.getnframes()) == (rate, 2, 2, count)
        return [complex(i, q) for i, q in struct.iter_unpack("<hh", stream.readframes(count))]


def kernel():
    # 60 dB Kaiser design, 4.8–6 kHz transition at 48 kHz. Evaluate I0
    # independently by periodic quadrature of its integral representation.
    beta = .1102 * (60 - 8.7)
    cosines = [math.cos(math.tau * n / 64) for n in range(64)]
    taps = []
    for k in range(-73, 74):
        arg = beta * math.sqrt(1 - (k / 73)**2)
        window = sum(math.exp(arg * c) for c in cosines)
        sinc = math.sin(math.tau * 5400 * k / INPUT_RATE) / (math.pi * k) if k else 10800 / INPUT_RATE
        taps.append(window * sinc)
    total = sum(taps)
    return [v / total for v in taps]


def check_output(path, shift):
    source = read_iq(LAB / "channels.wav", INPUT_RATE, COUNT)
    mixed = [s * phasor(shift, n, INPUT_RATE) for n, s in enumerate(source)]
    actual = read_iq(path, OUTPUT_RATE, COUNT // FACTOR)
    taps = kernel()
    # The causal startup holds sample zero to the left of the recording.
    padded = [mixed[0]] * (len(taps) - 1) + mixed
    phases = [taps[r::FACTOR] for r in range(FACTOR)]
    for m, observed in enumerate(actual):
        n = FACTOR * m
        expected = sum(t * v for t, v in zip(reversed(taps), padded[n:n + len(taps)]))
        poly = sum(sum(t * mixed[max(0, n - r - FACTOR * k)] for k, t in enumerate(branch))
                   for r, branch in enumerate(phases))
        assert abs(expected - poly) < 1e-8
        assert observed == complex(round(expected.real), round(expected.imag)), (m, observed, expected)

    # The last 512 samples span whole cycles of all selected/aliased tones.
    def amplitude(samples, freq):
        return abs(sum(s * phasor(-freq, n, OUTPUT_RATE) for n, s in enumerate(samples[-512:])) / 512)

    wanted, interferer, alias = (4096, 8192, 0) if shift == -6000 else (8192, 4096, 3000)
    alias_filtered = amplitude(actual, alias)
    alias_omitted = amplitude(mixed[::FACTOR], alias)
    level = amplitude(actual, 1500)
    assert abs(level / wanted - 1) < .003
    assert abs(alias_omitted - interferer) < 1
    assert alias_filtered < interferer * .001
    print(f"LO {shift} Hz: wanted {level:.3f} codes, alias {alias} Hz, "
          f"filtered {alias_filtered:.4f} codes, unfiltered {alias_omitted:.3f} codes")


def main(command):
    fixture = LAB / "channels.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "78a5f67795d82fcb0d7019d334a5a05f4f137d5b69da816d7d9cc0fda6982506"
    for n, sample in enumerate(read_iq(fixture, INPUT_RATE, COUNT)):
        tones = 4096 * phasor(7500, n, INPUT_RATE) + 8192j * phasor(18000, n, INPUT_RATE)
        assert sample == complex(round(tones.real), round(tones.imag)), n
    doc = json.loads((LAB / "decimate.s7diagram").read_text())
    assert doc["dt"] == 1 / OUTPUT_RATE and doc["studio_run"]["runtime_seconds"] == COUNT / INPUT_RATE
    schema = doc["schema"]
    mixer = next(e for e in schema["elements"] if e["id"] == "rotate")
    assert mixer["params"]["shift_hz"] == -6000
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(fixture, work)
        for shift in (-6000, -16500):
            mixer["params"]["shift_hz"] = shift
            outputs = []
            for model_rate in (OUTPUT_RATE, INPUT_RATE):
                schema["dt"] = 1 / model_rate
                schema["simulation"] = {"sample_rate_hz": model_rate, "frequency_hz": model_rate,
                                        "periods": COUNT * model_rate // INPUT_RATE}
                (work / "schema.json").write_text(json.dumps(schema))
                subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                               cwd=work, check=True, timeout=45)
                check_output(work / "output.wav", shift)
                outputs.append((work / "output.wav").read_bytes())
            assert outputs[0] == outputs[1], "model snapshot cadence changed the decimated recording"


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_output(Path(sys.argv[2]), int(sys.argv[3]))
    else:
        main(sys.argv[1:])
