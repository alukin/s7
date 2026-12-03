# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check two captures of the same carrier on different sample clocks."""
import cmath
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parents[2] / "education/mit-sdr/SDR02"
N = 768


def check_sampling(path, rate, shift):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getframerate(), wav.getnchannels(), wav.getsampwidth(), wav.getnframes()) == (rate, 2, 2, N)
        output = list(struct.iter_unpack("<hh", wav.readframes(N)))
    for n, pair in enumerate(output):
        carrier = cmath.rect(8192, math.tau * 18000 * n / rate)
        sampled = complex(round(carrier.real), round(carrier.imag))
        rotated = sampled * cmath.rect(1, math.tau * shift * n / rate)
        assert pair == (round(rotated.real), round(rotated.imag)), (n, pair, rotated)
    # Signed frequency from the aggregate phase advance of successive samples.
    products = sum(complex(*b) * complex(*a).conjugate() for a, b in zip(output, output[1:]))
    signed_hz = cmath.phase(products) * rate / math.tau
    alias = (18000 + shift + rate / 2) % rate - rate / 2
    assert abs(signed_hz - alias) < 0.02, (signed_hz, alias)


def main(command):
    for rate in (48000, 24000):
        doc = json.loads((LAB / f"sampling_{rate}.s7diagram").read_text())
        assert doc["dt"] == 1 / rate and doc["studio_run"]["runtime_seconds"] == N / rate
        schema = doc["schema"]
        schema["simulation"] = {"sample_rate_hz": rate, "frequency_hz": rate, "periods": N}
        mixer = next(e for e in schema["elements"] if e["id"] == "rotate")
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp)
            shutil.copy(LAB / f"iq_{rate}.wav", work)
            for shift in (-3000, 0):
                if shift == 0:
                    mixer["params"]["shift_hz"] = 0
                (work / "schema.json").write_text(json.dumps(schema))
                subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                               cwd=work, check=True, timeout=45)
                check_sampling(work / "output.wav", rate, shift)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_sampling(Path(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]))
    else:
        main(sys.argv[1:])
