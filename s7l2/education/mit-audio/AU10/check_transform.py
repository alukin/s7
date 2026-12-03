# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the streaming graph against whole-record resampling and explicit frame synthesis."""
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

LAB = Path(__file__).resolve().parent
RATE = 48000
COUNT = 12000
MARKERS = (4320, 5280)


def fixture():
    x = [0]*COUNT
    for n in range(384, 2112):
        x[n] = round(8000*math.sin(math.tau*(n%32)/32))
    for n in range(2304, 3840):
        t = (n-2304)/RATE
        x[n] = round(6000*math.sin(math.tau*(650*t + .5*(2600-650)*RATE/1536*t*t)))
    for n in MARKERS:
        x[n] = 12000
    return x


def read(path, channels):
    with wave.open(str(path), "rb") as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getnframes()) == (channels, 2, RATE, COUNT)
        return list(struct.iter_unpack("<"+"h"*channels, f.readframes(COUNT)))


def interpolate(x, t):
    k = math.floor(t)
    f = t-k
    return (1-f)*(x[k] if 0 <= k < len(x) else 0) + f*(x[k+1] if 0 <= k+1 < len(x) else 0)


def render(x, speed, pitch, hop, latency):
    direct = [interpolate(x, speed*(n-latency)) for n in range(COUNT)]
    granular = [0.]*COUNT
    # Synthesize each contiguous frame independently and scatter its weighted samples.
    for start in range(-hop, COUNT, hop):
        source_start = speed*(start-latency)
        for k in range(max(0, -start), min(2*hop, COUNT-start)):
            weight = 1-abs(k-hop)/hop
            granular[start+k] += weight*interpolate(x, source_start+pitch*k)
    return direct, granular


def rising_crossings(samples, start, end):
    return [n - samples[n]/(samples[n+1]-samples[n])
                 for n in range(start, end) if samples[n] <= 0 < samples[n+1]]


def tone_frequency(samples, start, end):
    crossings = rising_crossings(samples, start, end)
    assert len(crossings) >= 12
    return RATE*(len(crossings)-1)/(crossings[-1]-crossings[0])


def marker_support(samples, center, radius):
    positions = [n for n in range(round(center-radius), round(center+radius)+1) if abs(samples[n]) > 1]
    assert positions, center
    energy = sum(samples[n]**2 for n in positions)
    return positions[-1]-positions[0]+1, sum(n*samples[n]**2 for n in positions)/energy


def check(path, speed=.5, pitch=1., hop=192, latency=576):
    x = fixture()
    pairs = read(path, 2)
    direct, granular = render(x, speed, pitch, hop, latency)
    for n, ((l, r), a, b) in enumerate(zip(pairs, direct, granular)):
        assert abs(l-a) <= .50001 and abs(r-b) <= .50001, (n, (l,r), (a,b))
    left, right = zip(*pairs)
    start, end = round(latency+900/speed), round(latency+1600/speed)
    f_left = tone_frequency(left, start, end)
    assert abs(f_left-1500*speed) < .1
    chirp = rising_crossings(left, round(latency+2400/speed), round(latency+3750/speed))
    assert len(chirp) > 30
    chirp_error = 0.
    for a, b in zip(chirp, chirp[1:]):
        source_mid = speed*((a+b)/2-latency)
        expected_hz = speed*(650+(2600-650)*(source_mid-2304)/1536)
        chirp_error = max(chirp_error, abs(RATE/(b-a)-expected_hz))
    assert chirp_error < 4, chirp_error
    coherent = abs((pitch-speed)*hop/32-round((pitch-speed)*hop/32)) < 1e-12
    if coherent:
        f_right = tone_frequency(right, start, end)
        assert abs(f_right-1500*pitch) < .3
    else:
        # A half-cycle disagreement between grains cancels the tone at equal weights.
        assert (pitch-speed)*hop % 32 == 16
        assert max(abs(right[n]) for n in range(start, end) if n%hop == hop//2) == 0
        f_right = None
    radius = min(2*hop+4, 400/speed)
    for output in (left, right):
        events = [marker_support(output, latency+n/speed, radius) for n in MARKERS]
        assert abs(events[1][1]-events[0][1] - (MARKERS[1]-MARKERS[0])/speed) < .01
    span, _ = marker_support(right, latency+MARKERS[0]/speed, radius)
    print(f"advance {speed}, pitch {pitch}, hop {hop}: playback {f_left:.2f} Hz, "
          f"overlap-add {f_right}, impulse span {span} samples, chirp error {chirp_error:.2f} Hz")
    return pairs, span


def main(command):
    duplex = []
    if "--duplex" in command:
        i = command.index("--duplex")
        command, duplex = command[:i], command[i+1:]
        sys.path.insert(0, str(LAB.parent))
        from duplex_reference import compare_duplex
    x = fixture()
    assert read(LAB/"input.wav", 1) == [(v,) for v in x]
    doc = json.loads((LAB/"transform.s7diagram").read_text())
    assert doc["dt"] == 1/RATE and doc["studio_run"]["runtime_seconds"] == COUNT/RATE
    schema = doc["schema"]
    schema["simulation"] = dict(sample_rate_hz=RATE, frequency_hz=RATE, periods=COUNT)
    params = {e["id"]: e["params"] for e in schema["elements"]}
    assert [params[k]["value"] for k in ("speed","pitch","hop","latency")] == [.5,1,192,576]
    spans = {}
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        (work/"input.wav").write_bytes((LAB/"input.wav").read_bytes())
        for name, speed, pitch, hop, latency in [
                ("stretch", .5, 1, 192, 576), ("stretch and shift", .5, 1.5, 192, 576),
                ("pitch only", 1, 1.5, 192, 576), ("identity", 1, 1, 192, 576),
                ("short grains", .5, 1, 64, 576), ("phase cancellation", .5, 1, 160, 576),
                ("compression", 1.25, 1, 128, 3072), ("future read", 1.25, 1, 128, 0)]:
            for k,v in zip(("speed","pitch","hop","latency"), (speed,pitch,hop,latency)):
                params[k]["value"] = v
            (work/"schema.json").write_text(json.dumps(schema))
            run = subprocess.run([*command, "--schema", "schema.json", "--state-dir", "state"],
                                 cwd=work, capture_output=True, text=True, timeout=45)
            if name == "future read":
                assert run.returncode and "FractionalDelay delay must be within" in run.stderr, run
                continue
            assert run.returncode == 0, run.stderr
            pairs, spans[name] = check(work/"output.wav", speed, pitch, hop, latency)
            if name == "identity":
                assert pairs == [(v,v) for v in [0]*latency+x[:-latency]]
            if duplex and name in ("stretch", "stretch and shift", "compression"):
                compare_duplex(work, doc, x, pairs, duplex, RATE)
    assert spans["stretch"] > spans["short grains"] > spans["identity"]


if __name__ == "__main__":
    if sys.argv[1:2] == ["--check-output"]:
        check(Path(sys.argv[2]), pitch=float(sys.argv[3]))
    else:
        main(sys.argv[1:])
