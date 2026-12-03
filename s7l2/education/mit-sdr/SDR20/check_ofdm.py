# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check both vector transforms against direct complex sums and the serialized channel."""
import cmath
import json
import math
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
SIZE = 4
TICKS = 960
AMP = 2048


def transform(values, inverse=False):
    sign = 1 if inverse else -1
    return [sum(x*cmath.exp(sign*2j*math.pi*n*k/SIZE) for n,x in enumerate(values))
            / (SIZE if inverse else 1) for k in range(SIZE)]


def fixture(basis=False):
    rng = random.Random(2000)
    rows = []
    for frame in range(191):
        bins = [0j]*SIZE
        if basis:
            bins[frame%SIZE] = AMP
        else:
            for k in (1,3):
                bins[k] = complex(rng.choice((-AMP,AMP)),rng.choice((-AMP,AMP)))
        rows.append(bins)
    return rows


def streams(frames):
    inputs = []
    tx = [0j]*3
    for bins in frames:
        inputs.extend([*bins,0j])
        x = [complex(round(v.real),round(v.imag)) for v in transform(bins,True)]
        tx.extend([x[-1],*x])
    return inputs+[0j]*(TICKS-len(inputs)), tx+[0j]*(TICKS-len(tx))


def write(path,values):
    with wave.open(str(path),"wb") as f:
        f.setparams((2,2,RATE,0,"NONE","not compressed"))
        f.writeframes(b"".join(struct.pack("<hh",round(v.real),round(v.imag)) for v in values))


def read(path,channels=2):
    with wave.open(str(path),"rb") as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate()) == (channels,2,RATE)
        rows = struct.iter_unpack("<"+"h"*channels,f.readframes(f.getnframes()))
        return [complex(*r) if channels==2 else r[0] for r in rows]


def run(command,work,name,lag=1):
    doc = json.loads((LAB/(name+".s7diagram")).read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .020
    model = doc["schema"]
    if name=="receive":
        setting = next(n["params"] for n in model["elements"] if n["id"]=="long")
        assert setting["value"] == 0
        setting["value"] = lag-1
    model["simulation"] = dict(sample_rate_hz=RATE,frequency_hz=RATE,periods=TICKS)
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command,"--schema","schema.json","--state-dir","state"],cwd=work,
                       capture_output=True,text=True,timeout=45)
    assert p.returncode == 0,p.stdout+p.stderr


def check(command,work,basis):
    frames = fixture(basis)
    inputs,expected_tx = streams(frames)
    if not basis:
        assert read(LAB/"bins.wav") == inputs and read(LAB/"prefix.wav") == expected_tx
    write(work/"bins.wav",inputs)
    run(command,work,"transmit")
    tx = read(work/"transmitted.wav")
    assert tx == expected_tx
    write(work/"prefix.wav",tx)
    for lag in (1,2):
        run(command,work,"receive",lag)
        flags = read(work/"events.wav",1)
        ends = [7+5*j for j in range(len(frames))]
        assert len(flags)==TICKS and all(v in (0,1) for v in flags)
        assert [n for n,v in enumerate(flags) if v] == ends
        outputs = [read(work/f"bin{k}.wav") for k in range(SIZE)]
        assert all(len(v)==TICKS for v in outputs)
        rx = [x+(.5*tx[n-lag] if n>=lag else 0j) for n,x in enumerate(tx)]
        # Include startup and windows that cross a prefix; only emitted flags qualify a frame.
        history = [0j]*(SIZE-1)+rx
        for n in range(TICKS):
            for k,v in enumerate(transform(history[n:n+SIZE])):
                actual = outputs[k][n]
                assert abs(actual.real-v.real)<.501 and abs(actual.imag-v.imag)<.501
        errors,leak = [],[]
        for bins,end in zip(frames,ends):
            for k,x in enumerate(bins):
                circular = x*(1+.5*cmath.exp(-2j*math.pi*k*lag/SIZE))
                actual = outputs[k][end]
                errors.append(abs(actual-circular)**2)
                if x==0:
                    leak.append(abs(actual))
        rms = math.sqrt(sum(errors)/len(errors))/AMP
        print(f"{'basis' if basis else 'QPSK'}, echo delay {lag}, {len(ends)} frames, "
              f"RMS departure from circular response {rms:.6f} × {AMP}, peak null leakage {max(leak):.1f} PCM")
        if lag==1:
            assert rms<1e-10 and max(leak)==0
        else:
            assert rms>.05 and max(leak)>100


def main(command):
    plugin = os.environ.get("S7_EDUCATION_SPECTRAL_PLUGIN")
    if plugin:
        if not Path(plugin).is_file():
            print("SDR20 requires the optional s7spectral SDK plugin")
            sys.exit(77)
        command = [*command,"--plugin-dir",str(Path(plugin).parent)]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        check(command,work,False)
        check(command,work,True)


if __name__ == "__main__":
    main(sys.argv[1:])
