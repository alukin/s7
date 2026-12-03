# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Score complete, time-aligned data frames against independently synthesized OFDM symbols."""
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
TICKS = 960
A = 2048


def dft(x, inverse=False):
    sign = 1 if inverse else -1
    return [sum(z*cmath.exp(sign*2j*math.pi*k*n/4) for n,z in enumerate(x))/(4 if inverse else 1)
            for k in range(4)]


def pcm(z):
    return complex(round(z.real),round(z.imag))


def fixture(hz,origin,missing,notch=False):
    rng = random.Random(2100)
    samples, reference, frames = [0j]*origin, [0j]*origin, []
    previous = 0j
    while len(samples)+6 <= TICKS:
        index = len(frames)
        data = [complex(rng.choice((-A,A)),rng.choice((-A,A))) for _ in range(2)]
        bins = [2*A,data[0],-2*A,data[1]] if index else [0 if missing else 4*A,0,0,0]
        x = dft(bins,True)
        h0 = cmath.rect(.875,.45+.007*index)
        h1 = cmath.rect(.25,-.65+.012*index)
        if notch and index == 40:
            h1 = -1j*h0
        for z in [*x[-2:],*x]:
            n = len(samples)
            y = (h0*z+h1*previous)*cmath.rect(1,math.tau*hz*n/RATE)
            samples.append(pcm(y))
            reference.append(bins[1])
            previous = z
        frames.append((len(samples)-1,bins,h0,h1))
    return samples+[0j]*(TICKS-len(samples)), reference+[0j]*(TICKS-len(reference)), frames


def write(path,samples):
    with wave.open(str(path),"wb") as f:
        f.setparams((2,2,RATE,0,"NONE","not compressed"))
        f.writeframes(b"".join(struct.pack("<hh",int(z.real),int(z.imag)) for z in samples))


def read(path):
    with wave.open(str(path),"rb") as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate()) == (2,2,RATE)
        return [complex(i,q) for i,q in struct.iter_unpack("<hh",f.readframes(f.getnframes()))]


def run(command,work,origin,swap):
    doc = json.loads((LAB/"track.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .020
    model = doc["schema"]
    params = {n["id"]:n["params"] for n in model["elements"]}
    assert params["swap"]["value"] == 0 and params["origin"]["value"] == 3
    params["swap"]["value"] = int(swap)
    params["origin"]["value"] = origin
    model["simulation"] = dict(sample_rate_hz=RATE,frequency_hz=RATE,periods=TICKS)
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command,"--schema","schema.json","--state-dir","state"],cwd=work,
                       capture_output=True,text=True,timeout=45)
    assert p.returncode == 0,p.stdout+p.stderr


def check(command,work,hz=725,origin=3,*,swap=False,missing=False,late=False,notch=False):
    samples,reference,frames = fixture(hz,origin,missing,notch)
    write(work/"received.wav",samples)
    write(work/"reference1.wav",reference)
    start = origin+int(late)
    run(command,work,start,swap)
    status = read(work/"status.wav")
    assert len(status)==TICKS and all(v.real in (0,1) for v in status)
    ticks = [n for n,v in enumerate(status) if v.real]
    train = start+5
    if missing:
        assert not ticks and all(z==0j for z in status)
        return
    # Only this training correlation enters the receiver. Data never enters the CFO estimate.
    estimate = cmath.phase(samples[train]*samples[train-4].conjugate())*RATE/(math.tau*4)
    assert all(z.imag == (round(estimate) if n>=train else 0) for n,z in enumerate(status))
    if not late:
        assert abs(estimate-hz)<1 and ticks==[f[0] for i,f in enumerate(frames[1:],1) if not (notch and i==40)]
    outputs = [read(work/f"bin{k}.wav") for k in (1,3)]
    pilots = [read(work/f"pilot{k}.wav") for k in (0,2)]
    assert all(len(r)==TICKS for r in outputs+pilots)
    errors, channel_errors = [],[]
    predicted_ticks = []
    for end in range(train+6,TICKS,6):
        window = [samples[n]*cmath.rect(1,-math.tau*estimate*(n-train)/RATE)
                  for n in range(end-3,end+1)]
        y = dft(window)
        sign = -1 if swap else 1
        p0,p2 = sign*y[0]/(2*A), -sign*y[2]/(2*A)
        for measured,predicted in zip(pilots,(p0,p2)):
            assert abs(measured[end]-8192*predicted)<.75
        h0,h1 = (p0+p2)/2,(p0-p2)/2
        gain = [h0-1j*h1,h0+1j*h1]
        if min(abs(g)**2 for g in gain)<=.01:
            continue
        predicted_ticks.append(end)
        source_end,bins,direct,echo = frames[(end-train)//6]
        for k,g,measured in zip((1,3),gain,outputs):
            symbol = y[k]/g
            # Export uses normalized signed PCM with saturation.
            clipped = complex(max(-32768,min(32767,symbol.real)),max(-32768,min(32767,symbol.imag)))
            assert abs(measured[end]-clipped)<.76
            errors.append(abs(measured[end]-bins[k])**2)
            if not swap and not late:
                phase = math.tau*(hz*end-estimate*(end-train))/RATE
                theory = (direct+echo*cmath.exp(-2j*math.pi*k/4))*cmath.rect(1,phase)
                channel_errors.append(abs(g-theory))
        assert source_end+int(late)==end
    assert ticks==predicted_ticks and errors
    evm = math.sqrt(sum(errors)/len(errors))/(math.sqrt(2)*A)
    print(f"{len(ticks)} frames, {hz} Hz CFO estimated {estimate:.4f} Hz, swap={swap}, late={late}, RMS EVM {evm:.6f}")
    if late:
        assert evm>.1
    elif swap:
        assert abs(evm-2)<.002
    else:
        assert evm<.002 and max(channel_errors)<.003


def main(command):
    plugin = os.environ.get("S7_EDUCATION_SPECTRAL_PLUGIN")
    if plugin:
        if not Path(plugin).is_file():
            print("SDR21 requires the optional s7spectral SDK plugin")
            sys.exit(77)
        command = [*command,"--plugin-dir",str(Path(plugin).parent)]
    samples,ref,_ = fixture(725,3,False)
    assert samples==read(LAB/"received.wav") and ref==read(LAB/"reference1.wav")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        check(command,work)
        check(command,work,-1150,1)
        check(command,work,0,5)
        check(command,work,swap=True)
        check(command,work,late=True)
        check(command,work,missing=True)
        check(command,work,notch=True)


if __name__ == "__main__":
    main(sys.argv[1:])
