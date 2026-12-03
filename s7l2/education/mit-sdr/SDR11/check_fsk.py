# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check continuous-phase I/Q and both noncoherent symbol correlators."""
import cmath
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
LENGTH = 8
AMPLITUDE = 4096
SPACE = -1500
WORD = "0110100111000101"


def read(path, channels, rate):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (channels, 2, rate)
        return list(struct.iter_unpack("<" + "h"*channels, wav.readframes(wav.getnframes())))


def write(path, samples):
    with wave.open(str(path), "wb") as wav:
        wav.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        wav.writeframes(b"".join(struct.pack("<hh", round(z.real), round(z.imag)) for z in samples))


def waveform(bits, mark):
    cycles = 0
    for bit in bits:
        f = mark if bit == '1' else SPACE
        for k in range(LENGTH):
            yield cmath.rect(AMPLITUDE, math.tau*((cycles + k*f) % RATE)/RATE)
        cycles += LENGTH*f


def run(command, work, name, count, setting):
    doc = json.loads((LAB / (name + ".s7diagram")).read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {e["id"]: e["params"] for e in model["elements"]}
    if name == "modulate":
        assert params["mark"]["value"] == 4500
        params["mark"]["value"] = setting
    else:
        assert params["mark"]["shift_hz"] == -4500
        params["mark"]["shift_hz"] = -setting
        params["bit_out"]["frame_count"] = count
    params["out"]["frame_count"] = count
    model["simulation"] = {"sample_rate_hz": RATE, "frequency_hz": RATE, "periods": count}
    (work / "schema.json").write_text(json.dumps(model))
    result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                            capture_output=True, text=True, timeout=45)
    assert result.returncode == 0, result.stdout + result.stderr


def receive(command, work, bits, mark):
    samples = [complex(*pair) for pair in read(work/"carrier.wav", 2, RATE)]
    run(command, work, "detect", len(samples), mark)
    out = read(work/"output.wav", 2, RATE)
    decisions = read(work/"bits.wav", 1, RATE)
    assert len(samples) == len(out) == len(decisions) == LENGTH * len(bits)
    # Project each received symbol onto both tone bases in symbol-local time.
    bases = [[cmath.rect(1, -math.tau*f*k/RATE) for k in range(LENGTH)] for f in (SPACE, mark)]
    errors = 0
    leakage = []
    for m, bit in enumerate(bits):
        start = LENGTH * m
        block = samples[start:start+LENGTH]
        scores = [abs(sum(x*c for x, c in zip(block, basis)))/LENGTH for basis in bases]
        pos = start + LENGTH - 1
        assert all(abs(actual - ref) < .5000001 for actual, ref in zip(out[pos], scores)), (pos, out[pos], scores)
        decision = int(scores[1] > scores[0])
        assert decisions[pos] == (decision,)
        errors += decision != int(bit)
        leakage.append(scores[1 - int(bit)] / AMPLITUDE)
    return errors, sum(leakage)/len(leakage)


def main(command):
    fixture = LAB / "carrier.wav"
    assert hashlib.sha256(fixture.read_bytes()).hexdigest() == "1fd62dd4a7a4a04ef4b39a23a99afc7081eea65a865283088c8e1752d354e003"
    symbols = LAB / "symbols.wav"
    assert hashlib.sha256(symbols.read_bytes()).hexdigest() == "11cb718038bc700966574ea81d2acbe0a22b02c2ac22ad97673ecc10d981ed9c"
    bits = WORD*6
    assert read(symbols, 1, 6000) == [(int(b),) for b in bits]
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        shutil.copy(symbols, work)
        for mark in (4500, 1500):
            run(command, work, "modulate", LENGTH*len(bits), mark)
            generated = read(work/"generated.wav", 2, RATE)
            assert generated == [(round(z.real), round(z.imag)) for z in waveform(bits, mark)]
            if mark == 4500:
                assert generated == read(fixture, 2, RATE)
            shutil.copy(work/"generated.wav", work/"carrier.wav")
            errors, leak = receive(command, work, bits, mark)
            angle = math.pi*(mark-SPACE)/RATE
            theory = abs(math.sin(LENGTH*angle)/(LENGTH*math.sin(angle)))
            assert errors == 0 and abs(leak - theory) < .00018
            print(f"{mark-SPACE} Hz spacing: other-branch magnitude {leak:.6f} of input; predicted {theory:.6f}")

        # Equal energy orthogonal BFSK, magnitude decisions and complex AWGN.
        for idx, db in enumerate((4, 7, 10)):
            noise_sigma = AMPLITUDE*math.sqrt(LENGTH/(2*10**(db/10)))
            errors = total = 0
            for trial in range(8):
                source = random.Random(1100 + trial)
                noise = random.Random(11000 + 8*idx + trial)
                payload = "".join(str(source.getrandbits(1)) for _ in range(2048))
                write(work/"carrier.wav", (z + complex(noise.gauss(0, noise_sigma), noise.gauss(0, noise_sigma))
                                           for z in waveform(payload, 4500)))
                wrong, _ = receive(command, work, payload, 4500)
                errors += wrong
                total += len(payload)
            theory = .5 * math.exp(-10**(db/10) / 2)
            # Two-sided 99.9% Wilson interval for the measured bit-error probability.
            z = 3.290527
            p = errors / total
            center = p + z*z / (2*total)
            radius = z * math.sqrt(p*(1-p)/total + z*z/(4*total**2))
            divisor = 1 + z*z/total
            low, high = (center-radius)/divisor, (center+radius)/divisor
            assert low <= theory <= high, (db, errors, low, theory, high)
            print(f"{db} dB: {errors}/{total} errors, measured {p:.6f}, predicted {theory:.6f}, "
                  f"99.9% interval [{low:.6f}, {high:.6f}]")


if __name__ == "__main__":
    main(sys.argv[1:])
