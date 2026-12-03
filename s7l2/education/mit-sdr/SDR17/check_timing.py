# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check fractional symbol times, causal interpolation, clock offset and loss of timing."""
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
COUNT = 1536
RATE = 48000
AMPLITUDE = 8192


def pulse(x):
    # Raised cosine with rolloff 1/2. The limit at x=±1 is zero.
    if abs(x) < 1e-12:
        return 1.
    if abs(abs(x)-1) < 1e-12:
        return 0.
    return math.sin(math.pi*x)/(math.pi*x)*math.cos(math.pi*x/2)/(1-x*x)


def recording(period, origin, seed):
    rng = random.Random(seed)
    signs = [complex(rng.choice((-1,1)),rng.choice((-1,1))) for _ in range(math.ceil(COUNT/period)+12)]
    samples = []
    for n in range(COUNT):
        t = (n-origin)/period
        z = sum(signs[k]*pulse(t-k) for k in range(max(0, math.ceil(t-8)), min(len(signs),math.floor(t+8)+1)))
        samples.append(complex(round(AMPLITUDE*z.real),round(AMPLITUDE*z.imag)))
    return signs, samples


def read(path):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(),f.getsampwidth(),f.getframerate()) == (2,2,RATE)
        return list(struct.iter_unpack("<hh", f.readframes(f.getnframes())))


def write(path, samples):
    with wave.open(str(path), "wb") as f:
        f.setparams((2,2,RATE,0,"NONE","not compressed"))
        f.writeframes(b"".join(struct.pack("<hh",int(x.real),int(x.imag)) for x in samples))


def reference(samples, tracking):
    def interpolate(t):
        n = math.floor(t)
        if t == n:
            return samples[n]
        return samples[n]+(t-n)*(samples[n+1]-samples[n])
    t, duration, previous = 4., 8., None
    while t <= len(samples)-1:
        current = interpolate(t)
        yield t, current
        err = 0.
        if previous is not None and tracking:
            old_time, old_symbol = previous
            mid = interpolate((old_time+t)/2)
            err = (old_symbol.real-current.real)*mid.real/AMPLITUDE**2
        duration = max(7.85,min(8.15,duration+.012*err))
        previous = t,current
        t += duration+.4*err


def check(command, work, period, origin, seed, tracking=True, locks=True):
    signs,samples = recording(period,origin,seed)
    write(work/"timing.wav",samples)
    doc = json.loads((LAB/"recover.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .032
    model = doc["schema"]
    params = {n["id"]:n["params"] for n in model["elements"]}
    assert params["tracking"]["value"] == 1
    params["tracking"]["value"] = int(tracking)
    model["simulation"] = dict(sample_rate_hz=RATE,frequency_hz=RATE,periods=COUNT)
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command,"--schema","schema.json","--state-dir","state"],cwd=work,
                       capture_output=True,text=True,timeout=45)
    assert p.returncode == 0, p.stdout+p.stderr
    events, held = read(work/"events.wav"), read(work/"symbols.wav")
    assert len(events) == len(held) == COUNT
    last = (0,0)
    actual = []
    for n,((valid,back),pair) in enumerate(zip(events,held)):
        assert valid in (0,1)
        if valid:
            assert 0 <= back <= 10000
            actual.append((n,n-back/10000,pair))
            last = pair
        else:
            assert back == 0 and pair == last
    expected = list(reference(samples,tracking))
    for (tick,measured,pair),(t,value) in zip(actual,expected,strict=True):
        assert tick == math.ceil(t) and abs(measured-t) <= .000051, (tick,t,measured)
        assert abs(pair[0]-value.real) <= .501 and abs(pair[1]-value.imag) <= .501
    # Independent source clock and transmitted signs, with no receiver feedback in this oracle.
    recovered = [v[1] for v in actual]
    nearest = [round((t-origin)/period) for t in recovered]
    tail = list(zip(recovered[-48:],nearest[-48:]))
    rms = math.sqrt(sum((t-(origin+k*period))**2 for t,k in tail)/len(tail))
    slips = sum(abs(b-a-1) for a,b in zip(nearest,nearest[1:]))
    errors = sum((pair[0]>0) != (signs[k].real>0) or (pair[1]>0) != (signs[k].imag>0)
                 for (_,_,pair),k in zip(actual[-48:],nearest[-48:]))
    mean_period = (tail[-1][0]-tail[0][0])/(len(tail)-1)
    print(f"period {period}, origin {origin}, feedback {tracking}: {len(actual)} strobes, "
          f"tail RMS {rms:.4f} samples, mean period {mean_period:.5f}, slips {slips}, tail symbol errors {errors}")
    if locks:
        assert rms < .25 and slips == errors == 0 and abs(mean_period-period)<.02
    else:
        assert rms > 1.5 and slips > 0


def main(command):
    _,samples = recording(8.04,1.8,1700)
    assert read(LAB/"timing.wav") == [(int(z.real),int(z.imag)) for z in samples]
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        check(command,work,8.04,1.8,1700)
        check(command,work,8.04,1.8,1700,tracking=False,locks=False)
        check(command,work,7.96,2.75,1701)
        check(command,work,8.,3.5,1702)
        check(command,work,8.5,1.8,1700,locks=False)


if __name__ == "__main__":
    main(sys.argv[1:])
