# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the training solve, the equalizer impulse response and noise sensitivity."""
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
N = 768
RATE = 48000
A = 4096


def recording(h0, h1, singular=False, noise=0):
    rng = random.Random(1900)
    symbols = [complex(rng.choice((-1,1)), rng.choice((-1,1))) for _ in range(N)]
    if singular:
        symbols[:65] = [complex(1,z.imag) for z in symbols[:65]]
    pilot = [(int(z.real) if n <= 64 else 0,) for n,z in enumerate(symbols)]
    disturbance = random.Random(1919)
    rx = []
    for n,z in enumerate(symbols):
        echo = symbols[n-1] if n else 0
        r = A*(h0*z+h1*echo)
        rx.append((round(r.real + disturbance.gauss(0,noise)),round(r.imag + disturbance.gauss(0,noise))))
    return symbols,pilot,rx


def read(path, channels):
    with wave.open(str(path),"rb") as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate()) == (channels,2,RATE)
        return list(struct.iter_unpack("<"+"h"*channels,f.readframes(f.getnframes())))


def write(path, channels, rows):
    with wave.open(str(path),"wb") as f:
        f.setparams((channels,2,RATE,0,"NONE","not compressed"))
        f.writeframes(b"".join(struct.pack("<"+"h"*channels,*row) for row in rows))


def fit(pilot, rx):
    # Orthogonalize the delayed training column against the current one.
    a = [x for x, in pilot[1:65]]
    b = [x for x, in pilot[:64]]
    y = [i/A for i,q in rx[1:65]]
    projection = sum(i*j for i,j in zip(a,b))/sum(i*i for i in a)
    orth = [j-projection*i for i,j in zip(a,b)]
    norm = sum(x*x for x in orth)
    if norm == 0:
        return None
    h1 = sum(x*v for x,v in zip(orth,y))/norm
    h0 = sum(i*(v-h1*j) for i,j,v in zip(a,b,y))/sum(i*i for i in a)
    residual = [v-h0*i-h1*j for i,j,v in zip(a,b,y)]
    for column in (a,b):
        assert abs(sum(i*r for i,r in zip(column,residual))) < 1e-10
    return h0,h1


def check(command,work,h0,h1,*,noise=0,singular=False,enabled=True):
    sent,pilot,rx = recording(h0,h1,singular,noise)
    write(work/"pilot.wav",1,pilot)
    write(work/"received.wav",2,rx)
    doc = json.loads((LAB/"equalize.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {n["id"]:n["params"] for n in model["elements"]}
    assert params["enabled"]["value"] == 1
    params["enabled"]["value"] = int(enabled)
    model["simulation"] = dict(sample_rate_hz=RATE,frequency_hz=RATE,periods=N)
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command,"--schema","schema.json","--state-dir","state"],cwd=work,
                       capture_output=True,text=True,timeout=45)
    assert p.returncode == 0,p.stdout+p.stderr
    out = read(work/"recovered.wav",2)
    taps = read(work/"taps.wav",2)
    status = read(work/"status.wav",1)
    assert len(out) == len(taps) == len(status) == N
    fitted = fit(pilot,rx)
    usable = fitted is not None and abs(fitted[0]) > abs(fitted[1])
    assert usable == (not singular and abs(h0) > abs(h1))
    if fitted and noise:
        assert abs(fitted[0]-h0) < .005 and abs(fitted[1]-h1) < .005
    if fitted and not noise:
        assert abs(fitted[0]-h0)+abs(fitted[1]-h1) < 1e-12
    # Expand the inverse as a convolution with the geometric impulse response.
    # The raw sample at 63 supplies the initial state for the training handoff.
    if usable:
        direct,echo = fitted
        ratio = -echo/direct
        kernel = [ratio**j/direct for j in range(N-64)]
    for n,(pair,coeff,flag) in enumerate(zip(out,taps,status)):
        assert flag == (int(n >= 64 and usable),)
        if n < 64 or fitted is None:
            assert coeff == (0,0)
        else:
            assert all(abs(v-4096*x) <= .501 for v,x in zip(coeff,fitted))
        expected = complex(*rx[n])
        if n >= 64 and usable and enabled:
            expected = sum(v*complex(*rx[n-j]) for j,v in enumerate(kernel[:n-63]))
            expected += ratio**(n-63)*complex(*rx[63])
        assert abs(pair[0]-expected.real) <= .501 and abs(pair[1]-expected.imag) <= .501
    error = math.sqrt(sum(abs(complex(*pair)-A*z)**2 for pair,z in zip(out[256:],sent[256:]))/(2*(N-256)))/A
    print(f"channel ({h0}, {h1}), fit {fitted}, usable {usable}, output RMS error / axis amplitude {error:.6f}")
    return error


def main(command):
    _,pilot,rx = recording(1,.625)
    assert read(LAB/"pilot.wav",1) == pilot and read(LAB/"received.wav",2) == rx
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        assert check(command,work,1,.625) == 0
        assert check(command,work,1,.625,enabled=False) == .625
        assert check(command,work,.75,-.25) == 0
        normal = check(command,work,1,.625,noise=32)
        notch = check(command,work,1,-127/128,noise=32)
        assert notch > 3*normal
        check(command,work,1,.625,singular=True)
        check(command,work,.5,.75)


if __name__ == "__main__":
    main(sys.argv[1:])
