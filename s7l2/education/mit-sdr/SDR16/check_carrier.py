# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify signed carrier tracking, acquisition failure, cycle slips and BPSK ambiguity."""
import cmath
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
COUNT = 768


def recording(offset, phase, seed, step=0):
    rng = random.Random(seed)
    signs, samples = [], []
    for n in range(COUNT):
        if n % 8 == 0:
            sign = rng.choice((-1,1))
        # Continuous phase at the optional frequency change halfway through.
        cycles = (offset*n + step*max(0,n-COUNT//2))/RATE
        x = sign*cmath.rect(8192, phase + math.tau*cycles)
        samples.append((round(x.real), round(x.imag)))
        signs.append(sign)
    return signs, samples


def read(path):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate()) == (2,2,RATE)
        return list(struct.iter_unpack("<hh", f.readframes(f.getnframes())))


def run(command, work, samples, extra):
    with wave.open(str(work/"carrier.wav"), "wb") as f:
        f.setparams((2,2,RATE,0,"NONE","not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", *row) for row in samples))
    doc = json.loads((LAB/"recover.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == .016
    model = doc["schema"]
    params = {n["id"]: n["params"] for n in model["elements"]}
    assert params["offset"]["shift_hz"] == 0
    params["offset"]["shift_hz"] = extra
    model["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=len(samples))
    (work/"schema.json").write_text(json.dumps(model))
    p = subprocess.run([*command,"--schema","schema.json","--state-dir","state"], cwd=work,
                       capture_output=True, text=True, timeout=45)
    assert p.returncode == 0, p.stdout + p.stderr
    return read(work/"corrected.wav"), read(work/"loop.wav")


def check(command, work, offset, phase, seed, *, extra=0, step=0, locks=True, inverted=False):
    signs, samples = recording(offset, phase, seed, step)
    corrected, trace = run(command, work, samples, extra)
    assert len(corrected) == len(trace) == COUNT

    # Independent complex recurrence. Squaring removes the BPSK sign before taking phase.
    osc = 1+0j
    estimate = previous_command = 0.
    previous_angle = None
    unwrapped = 0.
    branches, phase_errors, residuals, decisions = [], [], [], []
    for n, (raw, pair, (hz, angle_code)) in enumerate(zip(samples, corrected, trace)):
        x = complex(*raw)*cmath.rect(1, math.tau*extra*n/RATE)*osc
        error = cmath.phase(x*x)/2
        estimate += 12*error
        assert abs(hz-estimate) <= .501 and abs(angle_code-10000*error) <= .501
        assert abs(pair[0]-x.real) <= .501 and abs(pair[1]-x.imag) <= .501
        osc *= cmath.rect(1, math.tau*previous_command/RATE)
        previous_command = -(600*error + estimate)

        # Remove the known transmitted sign to measure the actual residual carrier.
        measured = complex(*pair)*signs[n]
        angle = cmath.phase(measured)
        if previous_angle is None:
            unwrapped = angle
        else:
            unwrapped += math.remainder(angle-previous_angle, math.tau)
        previous_angle = angle
        branches.append(math.floor(unwrapped/math.pi+.5))
        phase_errors.append(math.remainder(unwrapped, math.pi))
        residuals.append(unwrapped)
        decisions.append(pair[0] > 0)
    if step:
        assert all(abs(hz-offset) <= 1 for hz,_ in trace[COUNT//2-64:COUNT//2])
    slips = sum(abs(a-b) for a,b in zip(branches, branches[1:]))
    # Estimate the residual slope on the last 64 samples in Hz.
    residual_hz = (residuals[-1]-residuals[-64])*RATE/(math.tau*63)
    target = offset+step+extra
    wrong = sum(decisions[n] != (signs[n] > 0) for n in range(COUNT-64,COUNT))
    if locks:
        assert abs(residual_hz) < .1 and max(map(abs, phase_errors[-64:])) < .001
        assert all(abs(hz-target) <= 1 for hz,_ in trace[-64:])
        assert slips == 0 and wrong == (64 if inverted else 0)
        # A known pilot sign resolves the constant binary ambiguity.
        polarity = (corrected[-64][0] > 0) == (signs[-64] > 0)
        assert all((decisions[n] == polarity) == (signs[n] > 0) for n in range(COUNT-63,COUNT))
    else:
        assert slips > 40 and abs(residual_hz) > 1500 and max(map(abs,phase_errors[-64:])) > 1
    print(f"{target:+} Hz, initial phase {phase:.3f}: final estimate {trace[-1][0]:+} Hz, "
          f"residual {residual_hz:+.4f} Hz, {slips} half-cycle slips, {wrong}/64 tail sign errors")


def main(command):
    assert recording(180,.45,1600)[1] == read(LAB/"carrier.wav")
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        check(command, work, 180,.45,1600)
        check(command, work, -180,-.45,1601)
        check(command, work, 900,.45,1602)
        check(command, work, 180,.45+math.pi,1600,inverted=True)
        check(command, work, 180,.45,1600,extra=2320,locks=False)
        check(command, work, 180,.45,1603,step=-360)


if __name__ == "__main__":
    main(sys.argv[1:])
