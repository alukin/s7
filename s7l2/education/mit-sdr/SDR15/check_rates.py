# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check cumulative BER/SER, sample alignment and AWGN theory using the saved graph."""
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
AMPLITUDE = 4096


def samples(count, db, data_seed, noise_seed):
    data = random.Random(data_seed)
    noise = random.Random(noise_seed)
    sigma = AMPLITUDE/math.sqrt(2*10**(db/10))
    sent = [tuple(data.choice((-AMPLITUDE, AMPLITUDE)) for _ in range(2)) for _ in range(count)]
    perturbation = [tuple(round(noise.gauss(0, sigma)) for _ in range(2)) for _ in range(count)]
    return sent, perturbation


def read(path):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate()) == (2, 2, RATE)
        return list(struct.iter_unpack("<hh", f.readframes(f.getnframes())))


def write(path, rows):
    with wave.open(str(path), "wb") as f:
        f.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", *row) for row in rows))


def measure(command, work, sent, noise, width, shift=0):
    assert len(sent) == len(noise) and width in (1, 2)
    write(work/"symbols.wav", sent)
    write(work/"noise.wav", noise)
    doc = json.loads((LAB/"count.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {e["id"]: e["params"] for e in model["elements"]}
    assert params["q_enabled"]["value"] == 1 and params["shift"]["value"] == 0
    params["q_enabled"]["value"] = width-1
    params["shift"]["value"] = shift
    for key in ("counts", "rates"):
        params[key]["frame_count"] = len(sent)
    model["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=len(sent))
    (work/"schema.json").write_text(json.dumps(model))
    result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                            cwd=work, capture_output=True, text=True, timeout=45)
    assert result.returncode == 0, result.stdout + result.stderr

    counts = read(work/"counts.wav")
    rates = read(work/"rates.wav")
    assert len(counts) == len(rates) == len(sent)
    bits = symbols = 0
    for k, (tx, e) in enumerate(zip(sent, noise)):
        ref = sent[k-shift] if k >= shift else (-AMPLITUDE, -AMPLITUDE)
        errors = sum((tx[j]+e[j] > 0) != (ref[j] > 0) for j in range(width))
        bits += errors
        symbols += int(errors != 0)
        assert counts[k] == (bits, symbols), (k, counts[k], bits, symbols)
        for code, fraction in zip(rates[k], (bits/(width*(k+1)), symbols/(k+1))):
            assert abs(code-min(32767, fraction*32768)) <= .500001
    return counts[-1]


def check_interval(errors, total, theory):
    # Two-sided 99.9% Wilson score interval. Each BPSK/QPSK axis uses independent noise.
    z = 3.290527
    p = errors/total
    divisor = 1 + z*z/total
    center = (p + z*z/(2*total))/divisor
    radius = z*math.sqrt(p*(1-p)/total + z*z/(4*total**2))/divisor
    assert center-radius <= theory <= center+radius, (errors, total, theory, center, radius)
    return f"{p:.6f} [{center-radius:.6f}, {center+radius:.6f}], predicted {theory:.6f}"


def main(command):
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        sent, noise = samples(768, 2, 1500, 15000)
        assert sent == read(LAB/"symbols.wav") and noise == read(LAB/"noise.wav")
        assert measure(command, work, sent, noise, 2) == (56,54)
        assert measure(command, work, sent, noise, 2, shift=1) == (788,591)

        # Correct, one flipped axis, two flipped axes, and a sample exactly on zero.
        sent = [(AMPLITUDE, AMPLITUDE)]*4
        noise = [(0,0), (-2*AMPLITUDE,0), (-2*AMPLITUDE,-2*AMPLITUDE), (0,-AMPLITUDE)]
        assert measure(command, work, sent, noise, 2) == (4,3)
        assert measure(command, work, sent, noise, 1) == (2,2)

        for width in (1,2):
            for db in (2,4,6):
                bits = words = total = 0
                for seed in range(8):
                    sent, noise = samples(2048, db, 15100+seed, 15200+100*width+8*db+seed)
                    b,s = measure(command, work, sent, noise, width)
                    bits += b
                    words += s
                    total += len(sent)
                p = .5*math.erfc(math.sqrt(10**(db/10)))
                print(f"{width} bits/symbol, {db} dB BER {check_interval(bits, width*total, p)}")
                print(f"{width} bits/symbol, {db} dB SER {check_interval(words, total, 1-(1-p)**width)}")


if __name__ == "__main__":
    main(sys.argv[1:])
