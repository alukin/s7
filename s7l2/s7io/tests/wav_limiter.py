# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the AU07 sample-peak limiter with a gain-domain recurrence."""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

from wav_identity import check_output, encode
from wav_noise_gate import FRAMES, LAB, RATE, tone


def check_limiter(path, samples, ceiling):
    gain = 1.0
    expected = bytearray()
    peak_code = ceiling * 32768
    for sample in samples:
        gain = min(1.0, gain / 0.99)
        if sample:
            gain = min(gain, peak_code / abs(sample))
        code = round(sample * gain)
        expected.extend(struct.pack("<hh", code, code))
    check_output(path, expected, 2)


def main(command):
    doc = json.loads((LAB / "limiter.s7diagram").read_text())
    assert doc["studio_run"]["runtime_seconds"] == FRAMES / RATE
    schema = doc["schema"]
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": FRAMES}
    ceiling = next(e for e in schema["elements"] if e["id"] == "ceiling")
    stepped = list(map(tone, range(FRAMES)))
    # Isolate a peak at startup, an exact-ceiling sample after silence,
    # then adjacent opposite-polarity full-scale peaks across a block boundary.
    spikes = [0] * FRAMES
    spikes[0] = -32768
    spikes[480] = 8192
    spikes[511:515] = [32767, -32768, 4096, -4096]
    spikes[-1] = 32767
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        shutil.copy(LAB / "tone.wav", work)

        def run(samples, level):
            (work / "schema.json").write_text(json.dumps(schema))
            subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                           cwd=work, check=True, timeout=45)
            check_limiter(work / "output.wav", samples, level)

        run(stepped, 0.25)
        ceiling["params"]["value"] = 0.125
        run(stepped, 0.125)
        ceiling["params"]["value"] = 0.25
        (work / "tone.wav").write_bytes(encode(struct.pack(f"<{FRAMES}h", *spikes), 1))
        run(spikes, 0.25)


if __name__ == "__main__":
    if sys.argv[1] == "--check-output":
        check_limiter(Path(sys.argv[2]), map(tone, range(FRAMES)), float(sys.argv[3]))
    else:
        main(sys.argv[1:])
