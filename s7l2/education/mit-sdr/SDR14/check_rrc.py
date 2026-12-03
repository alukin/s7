# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the finite matched-filter pair, decision phase and captured pulse tail."""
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
SPS = 8
HALF = 32
AMP = 4096
WORDS = ("0110100111000101", "1011010001110010")


def taps(beta):
    def pulse(t):
        if t == 0:
            return 1 + beta*(4/math.pi - 1)
        if abs(4*beta*t) == 1:
            angle = math.pi/(4*beta)
            return beta/math.sqrt(2)*((1+2/math.pi)*math.sin(angle) + (1-2/math.pi)*math.cos(angle))
        x = math.pi*t
        return (math.sin((1-beta)*x) + 4*beta*t*math.cos((1+beta)*x))/(x*(1-(4*beta*t)**2))

    raw = [pulse(n/SPS) for n in range(-HALF, HALF+1)]
    norm = math.sqrt(sum(v*v for v in raw))
    return [v/norm for v in raw]


def read(path, rate):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate()) == (2, 2, rate)
        return [complex(i,q) for i,q in struct.iter_unpack("<hh", f.readframes(f.getnframes()))]


def pcm(z):
    return complex(round(z.real), round(z.imag))


def write(path, rate, samples):
    with wave.open(str(path), "wb") as f:
        f.setparams((2, 2, rate, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", round(x.real), round(x.imag)) for x in samples))


def run(command, work, graph, count, h, phase=0):
    doc = json.loads((LAB/(graph+".s7diagram")).read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {e["id"]: e["params"] for e in model["elements"]}
    assert params["rrc"]["design_rate_hz"] == RATE
    assert max(abs(a-b) for a,b in zip(params["rrc"]["taps"], taps(.25), strict=True)) < 2e-15
    if h != taps(.25):
        params["rrc"]["taps"] = h if graph == "modulate" else h[::-1]
    assert params["clock"]["phase"] == 0
    params["clock"]["phase"] = phase
    params["out"]["frame_count"] = count
    if graph == "detect":
        params["matched"]["frame_count"] = count
    model["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=count)
    (work/"schema.json").write_text(json.dumps(model))
    result = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                            cwd=work, capture_output=True, text=True, timeout=45)
    assert result.returncode == 0, result.stdout + result.stderr


def shape(symbols, h):
    samples = [0j]*(SPS*len(symbols))
    for k,x in enumerate(symbols):
        for j,c in enumerate(h[:len(samples)-k*SPS]):
            samples[k*SPS+j] += c*x
    return [pcm(z) for z in samples]


def filter_at(samples, h, n):
    return sum(samples[n-j]*h[j] for j in range(min(n+1, len(h))))


def clean(command, work, payload, h):
    padded = payload + [0j]*16
    count = SPS*len(padded)
    write(work/"symbols.wav", RATE//SPS, padded)
    run(command, work, "modulate", count, h)
    generated = read(work/"generated.wav", RATE)
    assert generated == shape(padded, h)
    shutil.copy(work/"generated.wav", work/"carrier.wav")
    expected = [pcm(filter_at(generated, h[::-1], n)) for n in range(count)]
    for offset in (0,4):
        run(command, work, "detect", count, h, offset/SPS)
        assert read(work/"matched.wav", RATE) == expected
        held = read(work/"output.wav", RATE)
        assert held == [expected[n-(n-offset)%SPS] if n >= offset else 0j for n in range(count)]
        values = [held[2*HALF+SPS*k+offset] for k in range(len(payload))]
        evm = math.sqrt(sum(abs(a-b)**2 for a,b in zip(values,payload))/sum(abs(b)**2 for b in payload))
        if offset == 0:
            assert evm < .018
        elif len(payload) > 1:
            assert evm > .45
        print(f"Sample offset {offset}, RMS error / input RMS {evm:.6f}")
    return generated, expected


def noise_trials(command, work, h, db):
    # Each axis has energy AMP² per bit and the matched filter has unit noise gain.
    sigma = AMP/math.sqrt(2*10**(db/10))
    residuals = []
    trials = []
    for seed in range(8):
        data = random.Random(1400+seed)
        noise = random.Random(14000+100*db+seed)
        sent = [complex(data.choice((-AMP, AMP)), data.choice((-AMP, AMP))) for _ in range(2048)]
        shaped = shape(sent+[0j]*16, h)
        noisy = [x+complex(noise.gauss(0,sigma), noise.gauss(0,sigma)) for x in shaped]
        write(work/"carrier.wav", RATE, noisy)
        run(command, work, "detect", len(shaped), h)
        held = read(work/"output.wav", RATE)
        wrong = 0
        for k,symbol in enumerate(sent):
            measured = held[2*HALF+k*SPS]
            wrong += (measured.real > 0) != (symbol.real > 0)
            wrong += (measured.imag > 0) != (symbol.imag > 0)
        trials.append(wrong/(2*len(sent)))
        # Account for deterministic finite-span ISI and transmitter PCM quantization.
        clean_means = [filter_at(shaped, h, 2*HALF+k*SPS) for k in range(len(sent))]
        predicted = sum(math.erfc(math.copysign(1, symbol.real)*mean.real/(math.sqrt(2)*sigma)) +
                        math.erfc(math.copysign(1, symbol.imag)*mean.imag/(math.sqrt(2)*sigma))
                        for symbol,mean in zip(sent, clean_means))/(4*len(sent))
        residuals.append(trials[-1]-predicted)
    # Trial means are independent. Allow correlation between symbols within each trial.
    radius = 3.499*statistics.stdev(residuals)/math.sqrt(len(trials))  # 99% t interval, df=7
    delta = statistics.mean(residuals)
    ber = statistics.mean(trials)
    print(f"{db} dB: BER {ber:.6f}, finite-pulse prediction {ber-delta:.6f}, 99% half-width {radius:.6f}")
    assert abs(delta) <= radius


def main(command):
    data = [complex(*(AMP if word[k%16] == "1" else -AMP for word in WORDS)) for k in range(80)]
    assert read(LAB/"symbols.wav", RATE//SPS) == data+[0j]*16
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        for beta in (.25,.5):
            h = taps(beta)
            corr = [sum(a*b for a,b in zip(h,h[lag:])) for lag in range(0,len(h),SPS)]
            assert abs(corr[0]-1) < 1e-12
            bound = 2*sum(abs(c) for c in corr[1:])
            assert bound < (.018 if beta == .25 else .0041)
            print(f"Rolloff {beta}, peak-pair ISI bound {bound:.6f}")
            generated, _ = clean(command, work, data, h)
            if beta == .25:
                assert generated == read(LAB/"carrier.wav", RATE)
            _, response = clean(command, work, [complex(AMP,0)], h)
            assert max(range(len(response)), key=lambda n: abs(response[n])) == 2*HALF
            assert abs(response[2*HALF]-AMP) <= 2
            assert all(abs(response[2*HALF+i*SPS].real-AMP*c) <= 2 for i,c in enumerate(corr))
        for db in (2,4,6):
            noise_trials(command, work, taps(.25), db)


if __name__ == "__main__":
    main(sys.argv[1:])
