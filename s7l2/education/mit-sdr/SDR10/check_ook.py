# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check rectangular OOK, symbol-end decisions, preamble locations and BER."""
import hashlib
import json
import math
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
PREAMBLE = "1111100110101"
FRAME = "00000000" + PREAMBLE + "001101011001010101101001101"
CARRIER = (1, 1j, -1, -1j)
ON = 4096
MID = .062502


def read(path, channels, rate):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (channels, 2, rate)
        return list(struct.iter_unpack("<" + "h" * channels, wav.readframes(wav.getnframes())))


def write(path, samples):
    with wave.open(str(path), "wb") as wav:
        wav.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        wav.writeframes(b"".join(struct.pack("<hh", i, q) for i, q in samples))


def model(name):
    doc = json.loads((LAB / (name + ".s7diagram")).read_text())
    assert doc["dt"] == 1 / RATE and doc["studio_run"]["runtime_seconds"] == .016
    return doc["schema"]


def run(command, work, schema, count):
    schema["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": count}
    (work / "schema.json").write_text(json.dumps(schema))
    result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                            capture_output=True, text=True, timeout=45)
    assert result.returncode == 0, result.stdout + result.stderr


def check_receiver(command, work, samples, slope, truth, threshold=MID):
    schema = model("detect")
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert params["slope"]["value"] == 0 and params["threshold"]["initial_value"] == MID
    params["threshold"]["initial_value"] = threshold
    params["slope"]["value"] = slope
    params["out"]["frame_count"] = len(samples)
    write(work / "carrier.wav", samples)
    run(command, work, schema, len(samples))
    out = read(work / "output.wav", 2, RATE)
    assert len(out) == 4 * len(truth) == len(samples)
    baseband = [(i, q, -i, -q)[n % 4] for n, (i, q) in enumerate(samples)]
    decoded = ""
    markers = []
    for n, (bit, marker) in enumerate(out):
        mean = sum(baseband[max(0, n-3):n+1]) / (4 * 32768)
        expected = int(mean > threshold + slope * n / RATE)
        assert bit == expected, (n, bit, expected)
        if n % 4 == 3:
            decoded += str(expected)
        match = n % 4 == 3 and decoded.endswith(PREAMBLE)
        assert marker == int(match), (n, marker, match)
        if marker:
            markers.append(n)
    return sum(a != b for a, b in zip(decoded, truth)), markers


def wilson(errors, count):
    # Two-sided 99.9% Wilson score interval.
    z = 3.290526731
    p = errors / count
    center = p + z*z / (2*count)
    radius = z * math.sqrt(p*(1-p)/count + z*z/(4*count*count))
    denominator = 1 + z*z/count
    return (center-radius)/denominator, (center+radius)/denominator


def main(command):
    for file, digest in (("carrier.wav", "d733d066a40f59fd8d182d09d1356dc114a94c2b0955826b10cb8dfe1461f348"),
                         ("symbols.wav", "7ef3da4fa26f19cf288d8f4193028e4eae2b2e4d47018afd3b944145c2537481")):
        assert hashlib.sha256((LAB / file).read_bytes()).hexdigest() == digest
    truth = FRAME * 4
    assert read(LAB / "symbols.wav", 1, RATE // 4) == [(int(b),) for b in truth]
    axes = [(1, 0), (0, 1), (-1, 0), (0, -1)]
    golden = [(int(b) * ON * i, int(b) * ON * q) for b in truth for i, q in axes]
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(LAB / "symbols.wav", work)
        run(command, work, model("modulate"), len(golden))
        assert read(work / "generated.wav", 2, RATE) == read(LAB / "carrier.wav", 2, RATE) == golden
        for slope in (0, 8):
            errors, markers = check_receiver(command, work, golden, slope, truth)
            assert markers == ([83, 275] if slope else [83, 275, 467, 659])
            assert errors == (48 if slope else 0)
            print(f"drift {slope} FS/s: {errors} errors / {len(truth)} bits; preamble ends {markers}")

        ask = model("modulate")
        next(e for e in ask["elements"] if e["id"] == "floor")["params"]["value"] = .09375
        run(command, work, ask, len(golden))
        biased = read(work / "generated.wav", 2, RATE)
        assert biased == [((int(b)*ON + 3072)*i, (int(b)*ON + 3072)*q) for b in truth for i, q in axes]
        for cutoff in (MID, MID + .09375):
            errors, markers = check_receiver(command, work, biased, 0, truth, cutoff)
            assert errors == (truth.count("0") if cutoff == MID else 0)
            assert markers == ([] if cutoff == MID else [83, 275, 467, 659])
            print(f"two-level ASK threshold {cutoff:.6f} FS: {errors} errors, {len(markers)} frame markers")

        for index, db in enumerate((0, 4, 8)):
            sigma = ON / math.sqrt(10**(db / 10))
            errors = count = 0
            for trial in range(8):
                bits = random.Random(1000 + trial)
                noise = random.Random(10000 + 8*index + trial)
                payload = "".join(str(bits.getrandbits(1)) for _ in range(2048))
                samples = []
                for b in payload:
                    for c in CARRIER:
                        z = int(b)*ON*c
                        samples.append((round(z.real + noise.gauss(0, sigma)), round(z.imag + noise.gauss(0, sigma))))
                observed, _ = check_receiver(command, work, samples, 0, payload)
                errors += observed
                count += len(payload)
            theory = .5 * math.erfc(math.sqrt(10**(db/10)/2))
            lo, hi = wilson(errors, count)
            assert lo <= theory <= hi, (db, errors, lo, theory, hi)
            print(f"{db} dB: {errors}/{count}, BER {errors/count:.5f}, 99.9% CI [{lo:.5f}, {hi:.5f}], theory {theory:.5f}")


if __name__ == "__main__":
    main(sys.argv[1:])
