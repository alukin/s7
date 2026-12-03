# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check Gray labels, complex geometry, rolling EVM and AWGN decisions."""
import cmath
import json
import math
from pathlib import Path
import random
import shutil
import statistics
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
RMS_PCM = 8192                 # Quarter full scale at the symbol sampler
GRAY_ORDER = (-3, -1, 3, 1)   # Axis label interpreted as unsigned binary
NORMAL = statistics.NormalDist()


def write(path, rows):
    with wave.open(str(path), "wb") as f:
        f.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", *row) for row in rows))


def read(path, channels=2):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate()) == (channels, 2, RATE)
        return list(struct.iter_unpack("<" + "h"*channels, f.readframes(f.getnframes())))


def run(command, work, name, count, alphabet, phase=0., gain=1.):
    doc = json.loads((LAB/(name + ".s7diagram")).read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {n["id"]: n["params"] for n in model["elements"]}
    if name == "map":
        assert params["scale"]["factor"] == [.25/math.sqrt(10), 0]
        if alphabet == 4:
            params["inner"]["file_path"] = "qpsk_inner.wav"
            params["scale"]["factor"] = [.25/math.sqrt(2), 0]
        params["out"]["frame_count"] = count
    else:
        assert params["gain"]["factor"] == [1, 0] and params["phase"]["phase"] == 0
        params["gain"]["factor"] = [gain, 0]
        params["phase"]["phase"] = phase
        # For QPSK only the sign bit carries data. A zero boundary clears the low bit.
        if alphabet == 4:
            params["boundary"]["value"] = 0
        for key in ("labels", "report"):
            params[key]["frame_count"] = count
    model["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=count)
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"], cwd=work,
                       capture_output=True, text=True, timeout=45)
    assert p.returncode == 0, p.stdout + p.stderr


def axis_levels(alphabet):
    levels = (-1, 1) if alphabet == 4 else GRAY_ORDER
    scale = RMS_PCM/math.sqrt(2 * statistics.mean(x*x for x in levels))
    return [scale*x for x in levels]


def symbols(labels, levels):
    return [tuple(round(levels[v]) for v in pair) for pair in labels]


def receive(command, work, reference, received, alphabet, phase=0., gain=1.):
    write(work/"reference.wav", reference)
    write(work/"received.wav", received)
    run(command, work, "receive", len(received), alphabet, phase, gain)
    decisions = read(work/"labels.wav")
    evm = read(work/"evm.wav", 1)
    assert len(decisions) == len(evm) == len(received)
    levels = axis_levels(alphabet)
    rotation = cmath.rect(gain, phase)
    power = []
    labels = []
    for i, (input_pair, expected, codes) in enumerate(zip(received, reference, decisions)):
        actual = complex(*input_pair)*rotation
        power.append(abs(actual-complex(*expected))**2)
        predicted = math.sqrt(sum(power[-16:])/16)/RMS_PCM
        assert abs(evm[i][0] - 10000*predicted) < .501, (i, evm[i], predicted)
        decoded = tuple(v//2 for v in codes) if alphabet == 4 else codes
        for value, code in zip((actual.real, actual.imag), decoded):
            distances = [abs(value-x) for x in levels]
            assert 0 <= code < len(levels) and distances[code] <= min(distances)+1e-8
        labels.append(decoded)
    return labels, math.sqrt(statistics.mean(power))/RMS_PCM


def predictions(levels, sigma):
    sorted_axis = sorted(enumerate(levels), key=lambda item: item[1])
    edges = [-math.inf, *((x[1]+y[1])/2 for x,y in zip(sorted_axis, sorted_axis[1:])), math.inf]
    axis_error = bit_error = 0.
    for sent, x in enumerate(levels):
        cdf = [NORMAL.cdf((v-x)/sigma) for v in edges]
        for (other, _), a, b in zip(sorted_axis, cdf, cdf[1:]):
            axis_error += (sent != other)*(b-a)/len(levels)
            bit_error += (sent ^ other).bit_count()*(b-a)/len(levels)
    return 1-(1-axis_error)**2, bit_error/math.log2(len(levels))


def noisy(command, work, alphabet, db):
    levels = axis_levels(alphabet)
    bits = int(math.log2(alphabet))
    sigma = RMS_PCM/math.sqrt(2*bits*10**(db/10))
    symbol_loss, bit_loss = [], []
    for seed in range(8):
        source = random.Random(1300 + seed)
        noise = random.Random(13000 + 100*db + seed)
        sent = [tuple(source.randrange(len(levels)) for _ in range(2)) for _ in range(2048)]
        reference = symbols(sent, levels)
        received = [tuple(round(v+noise.gauss(0, sigma)) for v in row) for row in reference]
        decoded, _ = receive(command, work, reference, received, alphabet)
        for pair, decision in zip(sent, decoded):
            symbol_loss.append(int(pair != decision))
            bit_loss.append(sum((a ^ b).bit_count() for a,b in zip(pair, decision))/bits)
    for name, losses, theory in zip(("SER", "BER"), (symbol_loss, bit_loss), predictions(levels, sigma)):
        measured = statistics.mean(losses)
        radius = 3.291*statistics.stdev(losses)/math.sqrt(len(losses))
        print(f"M={alphabet} {db} dB {name} {measured:.6f} ± {radius:.6f}, predicted {theory:.6f}")
        assert abs(measured-theory) <= radius


def main(command):
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        labels = [divmod((5*i+3*k)%16, 4) for k in range(48) for i in range(16)]
        for file, expected in (("sign.wav", [(a//2,b//2) for a,b in labels]),
                               ("inner.wav", [(a%2,b%2) for a,b in labels]),
                               ("qpsk_inner.wav", [(1,1)]*len(labels))):
            assert read(LAB/file) == expected
            shutil.copy(LAB/file, work)
        assert read(LAB/"received.wav") == read(LAB/"reference.wav")
        for alphabet in (4,16):
            sent = [(a//2,b//2) for a,b in labels] if alphabet == 4 else labels
            run(command, work, "map", len(sent), alphabet)
            mapped = read(work/"generated.wav")
            fixture = "qpsk_reference.wav" if alphabet == 4 else "reference.wav"
            assert mapped == symbols(sent, axis_levels(alphabet)) == read(LAB/fixture)
            for phase, gain in ((0,1), (math.pi/2,1), (0, .5)):
                decoded, evm = receive(command, work, mapped, mapped, alphabet, phase, gain)
                assert abs(evm - abs(cmath.rect(gain, phase)-1)) < .0001
                if phase:
                    assert all(a != b for a,b in zip(decoded,sent))
                elif gain == 1 or alphabet == 4:
                    assert decoded == sent
                else:
                    assert sum(a != b for a,b in zip(decoded,sent)) == 3*len(sent)//4
            for db in (2,4,6):
                noisy(command, work, alphabet, db)


if __name__ == "__main__":
    main(sys.argv[1:])
