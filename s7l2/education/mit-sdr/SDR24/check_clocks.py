# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Recover relative timing and carrier error from the two graph output records."""
import argparse
import cmath
import json
import math
from pathlib import Path
import random
import statistics
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
BLOCK = 480
COUNT = 20 * BLOCK
TONE = 3000


def envelope(seed):
    rng = random.Random(seed)
    levels = [rng.uniform(.12, .65) for _ in range(COUNT // 8 + 20)]

    def amplitude(t):
        chip = math.floor(t / 8)
        fraction = t / 8 - chip
        blend = .5 - .5 * math.cos(math.pi * fraction)
        return levels[chip + 8] * (1-blend) + levels[chip + 9] * blend
    return amplitude


def fixture(ppm, delay, cfo, jitter, independent=False, phase_resets=False):
    reference = envelope(2400)
    second = envelope(2499) if independent else reference
    rng = random.Random(2407)
    timing = [rng.gauss(0, jitter) for _ in range(COUNT // BLOCK)]
    phases = [rng.uniform(-math.pi, math.pi) if phase_resets else 0. for _ in timing]
    a, b = [], []
    for n in range(COUNT):
        u = (n - delay) / (1 + ppm * 1e-6) + timing[n // BLOCK]
        for rows, time, amplitude, frequency, phase in (
                (a, n, reference, TONE, 0), (b, u, second, TONE+cfo, .7 + phases[n // BLOCK])):
            z = cmath.rect(32768 * amplitude(time), phase + math.tau * frequency * time / RATE)
            rows.append((round(z.real), round(z.imag)))
    return a, b


def write(path, rows):
    with wave.open(str(path), "wb") as f:
        f.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        f.writeframes(b"".join(struct.pack("<hh", *row) for row in rows))


def read(path):
    with wave.open(str(path), "rb") as f:
        if (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) != (2, 2, RATE, COUNT):
            raise ValueError("expected a 9600-frame stereo PCM16 record at 48000 Hz")
        return list(struct.iter_unpack("<hh", f.readframes(COUNT)))


def window_lag(a, b, start):
    # Compare the same central B samples at every lag and keep the window
    # inside a single jitter block. Subtract each window's local DC power.
    left, right = start + 40, start + BLOCK - 40
    target = b[left:right]
    mean = statistics.mean(target)
    target = [v-mean for v in target]
    energy = sum(v*v for v in target)
    if not energy:
        raise ValueError("no shared timing feature")
    scores = []
    for lag in range(-32, 33):
        source = a[left-lag:right-lag]
        mean = statistics.mean(source)
        centered = [v-mean for v in source]
        norm = math.sqrt(energy * sum(v*v for v in centered))
        scores.append(sum(x*y for x,y in zip(centered, target)) / norm if norm else 0.)
    k = max(range(len(scores)), key=scores.__getitem__)
    if k in (0, len(scores)-1) or scores[k] < .85:
        raise ValueError("no shared timing feature inside the lag search")
    low, peak, high = scores[k-1:k+2]
    return k-32 + .5*(low-high)/(low-2*peak+high)


def analyze(power, cross):
    a, b = zip(*power)
    # One observation per independent block. Fit lag(n) = intercept + slope*n.
    starts = range(0, COUNT, BLOCK)
    lags = [window_lag(a, b, start) for start in starts]
    centers = [start + (BLOCK-1)/2 for start in starts]
    xm, ym = statistics.mean(centers), statistics.mean(lags)
    xx = sum((x-xm)**2 for x in centers)
    slope = sum((x-xm)*(y-ym) for x,y in zip(centers,lags)) / xx
    intercept = ym - slope*xm
    errors = [y-intercept-slope*x for x,y in zip(centers,lags)]
    sigma = math.sqrt(sum(v*v for v in errors) / (len(lags)-2))
    scale = 1/(1-slope)
    # Ignore jumps between independently displaced blocks when measuring CFO.
    z = [complex(i,q) for i,q in cross]
    advance = sum(z[n] * z[n-1].conjugate() for n in range(1,COUNT) if n % BLOCK)
    observed_hz = cmath.phase(advance)*RATE/math.tau
    cfo = scale*(TONE+observed_hz)-TONE
    phase = []
    for n, value in enumerate(z):
        block = n//BLOCK
        lag = lags[block] + slope*(n-centers[block])
        predicted = math.tau*(cfo*n - (TONE+cfo)*lag)/RATE
        if value:
            phase.append(value/abs(value) * cmath.rect(1, -predicted))
    if not phase:
        raise ValueError("no cross phase")
    mean_phase = sum(phase)/len(phase)
    raw = [v/abs(v) for v in z if v]
    return dict(ppm=(scale-1)*1e6, ppm_se=1e6*scale**2*sigma/math.sqrt(xx),
                lag_samples=intercept, lag_se=sigma*math.sqrt(1/len(lags)+xm*xm/xx),
                jitter_samples=sigma, cfo_hz=cfo, phase_rad=cmath.phase(mean_phase),
                raw_coherence=abs(sum(raw)/len(raw)), corrected_coherence=abs(mean_phase))


def timing_report(result, epochs=None):
    report = dict(result, epoch_source="delivered_index", arrival_difference_us=None)
    if epochs is None:
        return report
    a, b = epochs["a"], epochs["b"]
    if (a["kind"] != b["kind"] or a["kind"] not in ("synthetic_reference", "calibrated_hardware")
            or not a["domain"] or a["domain"] != b["domain"]):
        raise ValueError("frame-zero timestamps require a shared reference domain")
    for clock in (a, b):
        if clock.get("contiguous_frames") != COUNT:
            raise ValueError("epoch mapping requires a continuous 9600-frame capture")
        if type(clock["frame_zero_ns"]) is not int or type(clock["error_bound_ns"]) is not int or clock["error_bound_ns"] < 0:
            raise ValueError("timestamps need integer nanoseconds and a nonnegative error bound")
    difference = (b["frame_zero_ns"] - a["frame_zero_ns"]) / 1000
    report.update(epoch_source=a["kind"],
                  arrival_difference_us=difference + 1e6*result["lag_samples"]/RATE,
                  epoch_error_bound_us=(a["error_bound_ns"] + b["error_bound_ns"]) / 1000,
                  fit_se_us=1e6*result["lag_se"]/RATE)
    return report


def verify(command):
    doc = json.loads((LAB/"compare.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == COUNT/RATE
    schema = doc["schema"]
    schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    with tempfile.TemporaryDirectory() as directory:
        work = Path(directory)
        (work/"schema.json").write_text(json.dumps(schema))
        for ppm, delay, cfo, jitter, independent, resets in [
                (400, 10, 25, .22, False, False), (-650, -5, -48, .15, False, False),
                (0, 0, 0, 0, False, False), (400, 10, 25, .22, True, False),
                (400, 10, 25, .22, False, True)]:
            a, b = fixture(ppm, delay, cfo, jitter, independent, resets)
            if ppm == 400 and not independent and not resets:
                assert a == read(LAB/"a.wav") and b == read(LAB/"b.wav")
            write(work/"a.wav", a)
            write(work/"b.wav", b)
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, capture_output=True, text=True, timeout=45)
            assert run.returncode == 0, run.stderr
            power, cross = read(work/"power.wav"), read(work/"cross.wav")
            for ax, bx, measured, product in zip(a, b, power, cross):
                x, y = complex(*ax), complex(*bx)
                z = x.conjugate()*y/32768
                exact = (abs(x)**2/32768, abs(y)**2/32768, z.real, z.imag)
                assert all(abs(actual-ref) <= .500001 for actual,ref in zip((*measured,*product), exact))
            if independent:
                try:
                    analyze(power, cross)
                except ValueError as exc:
                    assert "shared timing feature" in str(exc)
                else:
                    raise AssertionError("unrelated pilots qualified for a timing fit")
                continue
            result = analyze(power, cross)
            print(json.dumps(result))
            assert abs(result["ppm"]-ppm) < max(1, 3*result["ppm_se"])
            assert abs(result["lag_samples"]-delay/(1+ppm*1e-6)) < max(.01, 3*result["lag_se"])
            assert abs(result["jitter_samples"]-jitter) < .1
            assert abs(result["cfo_hz"]-cfo) < .25
            if resets:
                assert result["corrected_coherence"] < .5
                continue
            assert result["corrected_coherence"] > .998 and abs(result["phase_rad"]-.7) < .025
            if cfo:
                assert result["raw_coherence"] < .1

            assert timing_report(result)["arrival_difference_us"] is None
            epochs = json.loads((LAB/"synthetic_epochs.json").read_text())
            report = timing_report(result, epochs)
            reference_us = 2000 + delay/(1+ppm*1e-6) * 1e6/RATE
            assert abs(report["arrival_difference_us"]-reference_us) < max(.1, 3*report["fit_se_us"])
            assert report["epoch_error_bound_us"] == .5
            for edit in ({"domain": "unrelated"}, {"kind": "host_arrival"}, {"contiguous_frames": 479}):
                invalid = dict(epochs, b=dict(epochs["b"], **edit))
                try:
                    timing_report(result, invalid)
                except ValueError:
                    pass
                else:
                    raise AssertionError("unmapped timestamps accepted")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--measure"]:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("--measure", action="store_true")
        parser.add_argument("--epochs", type=Path)
        args = parser.parse_args()
        epochs = json.loads(args.epochs.read_text()) if args.epochs else None
        print(json.dumps(timing_report(analyze(read("power.wav"), read("cross.wav")), epochs), indent=2))
    else:
        verify(sys.argv[1:])
