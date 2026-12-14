#!/usr/bin/env python3
# SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Device-free check of measure_analog_loopback.py's analysis on synthetic recordings."""
from array import array
import json
import math
from pathlib import Path
import random
import subprocess
import sys
import tempfile

TOOL = Path(__file__).with_name("measure_analog_loopback.py")
RATE, MARKER = 48000, 4800


def marker():
    out = []
    for i in range(MARKER):
        t = i / RATE
        w = .5 - .5 * math.cos(2 * math.pi * i / (MARKER - 1))
        out.append(int(800 * w * math.sin(2 * math.pi * (500 * t + 95000 * t * t))))
    return out


def synthesize(folder, delay, seconds=4, skip_at=None, corrupt_at=None, click_at=None, effect=None, warning=""):
    """Simulate the provider's records for an analog loop of `delay` frames.

    Each output->input channel inverts polarity at -9 dB and adds noise.
    skip_at drops 64 written playback frames at that written index (as an
    unreported period skip would); corrupt_at breaks the graph identity;
    click_at adds a loud 300-frame click to capture 1, louder than the
    returned marker, at that index. effect "delay" makes the graph a
    one-sample delay and records a diagram with Delay elements; "delay-missing"
    records that diagram but leaves the graph an identity.
    """
    rng = random.Random(7)
    ref = marker()
    n = seconds * RATE
    out0 = [ref[i % RATE] if i >= RATE and i % RATE < MARKER else 0 for i in range(n)]
    cap0, cap1, out1 = [0] * n, [0] * n, [0] * n

    def played(stream, i):  # sample at the jack `delay` frames after written index i
        j = i - delay
        if skip_at is not None and j >= skip_at - 64:
            j += 64
        return stream[j] if 0 <= j < n else 0

    for i in range(n):
        cap0[i] = int(-0.35 * played(out0, i)) + rng.randint(-8, 8)
        # Graph identity (written index equals capture index), or one sample later.
        if effect == "delay":
            out1[i] = cap0[i - 1] if i else 0
        elif effect == "hard-clip":
            out1[i] = round(0.02 * max(-32768, min(32768, 128 * cap0[i])))
        else:
            out1[i] = cap0[i]
        cap1[i] = int(-0.35 * played(out1, i)) + rng.randint(-8, 8)
    if click_at is not None:
        for i in range(click_at, click_at + 300):
            cap1[i] += 2000 if i % 2 else -2000
    if corrupt_at is not None:
        out1[corrupt_at] += 1
    interleave = lambda a, b: array("h", (v for pair in zip(a, b) for v in pair))
    (folder / "capture.i16").write_bytes(interleave(cap0, cap1).tobytes())
    (folder / "output.i16").write_bytes(interleave(out0, out1).tobytes())
    (folder / "marker.i16").write_bytes(array("h", ref).tobytes())
    (folder / "service.ns").write_bytes(array("q", [40000] * (n // 64)).tobytes())
    (folder / "s7hw.log").write_text(
        "startup_silence_frames=128\nstatus=ok graph_frames=%d transferred_frames=%d playback_frames=%d "
        "emergency_output_frames=0 native_error=0\n%s" % (n, n, n, warning))
    if effect in ("delay", "delay-missing"):
        (folder / "identity.s7diagram").write_text(json.dumps({"schema": {"elements": [
            {"id": "capture", "type": "AudioSource"}, {"id": "playback", "type": "AudioSink"},
            {"id": "delay0", "type": "Delay"}, {"id": "delay1", "type": "Delay"}]}}))
    record = {"run": folder.name, "block_frames": 64, "queue_frames": 128, "latency_frames": 128, "load": "normal"}
    if effect == "hard-clip":
        record["effect"] = effect
    (folder / "analysis.json").write_text(json.dumps(record))


def main():
    cases = {"exact": dict(delay=477), "identity": dict(delay=477, corrupt_at=70000),
             "skip": dict(delay=477, skip_at=2 * RATE + 20000),
             "click": dict(delay=477, click_at=RATE + 2 * 477 + 12000,
                           warning="s7gstreamer warning: possible live playback gap: 1 events, 64 frames in this run\n"),
             "delay": dict(delay=477, effect="delay"), "delay_missing": dict(delay=477, effect="delay-missing"),
             "clip": dict(delay=477, effect="hard-clip"), "clip_mismatch": dict(delay=477, effect="hard-clip", corrupt_at=70000)}
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for name, kwargs in cases.items():
            (work / name).mkdir()
            synthesize(work / name, **kwargs)
        python = [sys.executable, "-S"] if sys.flags.no_site else [sys.executable]
        proc = subprocess.run([*python, str(TOOL), "--analyse-only", str(work)], capture_output=True, text=True)
        results = {p.parent.name: json.loads(p.read_text()) for p in work.glob("*/analysis.json")}
    exact, identity, skip, click = results["exact"], results["identity"], results["skip"], results["click"]
    assert proc.returncode == 1, proc.stdout + proc.stderr
    assert exact["passed"] and exact["in_to_out_frames"] == [477, 477, 477], exact
    assert exact["out_to_in_frames"] == [477, 477] and exact["interface_path_frames"] == 349, exact
    assert exact["polarity"] == ["inverted", "inverted"], exact
    assert not identity["passed"] and "differs from the captured input at frame 70000" in identity["failure"], identity
    assert not skip["passed"] and "analog discontinuity" in skip["failure"], skip
    assert "marker 3: 413" in skip["failure"], skip
    assert click["passed"] and click["in_to_out_frames"] == [477, 477, 477], click
    assert click["possible_playback_gaps"] == 1, click
    delay, missing = results["delay"], results["delay_missing"]
    assert delay["passed"] and delay["effect"] == "delay" and delay["in_to_out_frames"] == [478, 478, 478], delay
    assert not missing["passed"] and "differs from the delayed captured input" in missing["failure"], missing
    clip, mismatch = results["clip"], results["clip_mismatch"]
    assert clip["passed"] and clip["in_to_out_frames"] == [477, 477, 477], clip
    assert not mismatch["passed"] and "differs from the reference at frame 70000" in mismatch["failure"], mismatch
    print("measure_analog_loopback analysis: identity, playback skips, clicks, delay and clipping cases passed")


if __name__ == "__main__":
    main()
